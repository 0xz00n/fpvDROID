// kp_hdz_tests: HDZero, kepyur's decoder (dsp/hdz), on the synthetic transmitter (tools/hdz_tx.h) (ctest: "hdz").
// kepyur checks its decoder on recordings of a real VTX that are not public; these check what fpvDROID adds around
// it: that the transmitter the other tests, kp_gen --hdz and kp_sim rely on is one the decoder takes (its carriers,
// its picture), and the decoder on it as the radio runs it: one antenna, two combined, the better of two; in each
// of the VTX modes it takes (mode.h), and a VTX that changes mode; and the VTX's status byte for its mode.
//
//   kp_hdz_tests          every case; exits 1 if any fails
//   kp_hdz_tests -v       ... with each run's numbers
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "band.h"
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
// symbol's quarter of the scattered ones).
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
  }
}

// The transmitter's frames are laid out as a real VTX's (hdz_tx.h carries_cells): in each mode a frame's own picture
// symbols have no room for its whole picture, and with the next frame's first symbols (720p60 and 1080p30 symbol 2,
// 540p90 crop 0 to 2: mode.h TAIL_END) they have. So the decoder's frames in the tests below end as they do on the
// air.
static void the_frames_room() {
  const hdztx::Layout &L = hdztx::layout();
  for (const hdz::Mode *mp : hdz::kModes) {
    const hdz::Mode &m = *mp;
    // the cells a frame's own picture symbols carry, the most any frame's do, and with the next frame's first symbols
    // the fewest, through every place the long frame and 540p90 crop's odd symbols (one in 62) take. (To the cell:
    // 1080p30's symbol 2 has some 30 cells more than its frame still needs, as the real VTX's has.)
    size_t most = 0, fewest_whole = SIZE_MAX, before = 0;  // before: the frame before's own
    uint64_t sym = 0;
    for (int f = 0; f < 62 * m.long_every; f++) {
      size_t first = 0, own = 0;
      for (int s = 0; s < hdztx::frame_length(m, f); s++, sym++)
        if (hdztx::carries_cells(m, s, sym)) (s <= hdz::TAIL_END ? first : own) += size_t(L.n_cell[hdztx::pilot_phase(sym)]);
      if (f > 0) fewest_whole = std::min(fewest_whole, before + first);
      most = std::max(most, own), before = own;
    }
    if (g_verbose)
      std::printf("%s: of a picture's %zu cells its frame's own symbols carry at most %zu, with the next frame's "
                  "first at least %zu\n", m.name, m.stream(), most, fewest_whole);
    CHECK(most < m.stream());
    CHECK(fewest_whole >= m.stream());
  }
}

// What the picture's blocks say a pixel is (the decoder's colour conversion, before its rounding).
static void expected_rgb(const hdztx::Picture &p, int x, int y, float rgb[3]) {
  const float L = p.y[y / 8][x / 8], cb = p.cb[y / 8][x / 16], cr = p.cr[y / 8][x / 16];
  rgb[0] = L + 1.402f * cr, rgb[1] = L - 0.344f * cb - 0.714f * cr, rgb[2] = L + 1.772f * cb;
}

// The test card's cells through the decoder's block decoder, in each mode: every block's middle pixel as the card
// has it. Its blocks carry their mean alone and three ripples at their least, so within a few levels.
static void the_picture() {
  for (const hdz::Mode *mp : hdz::kModes) {
    const hdz::Mode &m = *mp;
    const hdztx::Picture card = hdztx::test_card(5, m);
    std::vector<uint8_t> cells;
    hdztx::encode(card, m, cells);
    CHECK(cells.size() == m.stream());
    std::vector<uint8_t> rgbx(size_t(m.w) * m.h * 4);
    hdz::decode_frame(m, cells.data(), cells.size(), rgbx.data());
    float worst = 0;
    int sent = 0;
    for (int y = 4; y < m.h; y += 8)
      for (int x = 4; x < m.w; x += 8) {
        float want[3];
        expected_rgb(card, x, y, want);
        const uint8_t *px = &rgbx[(size_t(y) * m.w + x) * 4];
        for (int c = 0; c < 3; c++) worst = std::max(worst, std::fabs(std::clamp(want[c], 0.f, 255.f) - px[c]));
        sent++;
      }
    if (g_verbose) std::printf("picture %s: %d blocks, worst %.1f levels off\n", m.name, sent, worst);
    CHECK(worst <= 6);
    // and the box is where the card puts it (rows 70 to 77 of 720p60's 90): white on the ramp
    const uint8_t *box = &rgbx[(size_t(m.rows * 7 / 9 * 8 + 4) * m.w + 5 * 16 + 8) * 4];
    CHECK(box[0] > 220 && box[1] > 220 && box[2] > 220);
  }
}

// ---------------------------------------------------------------------------------------- decoding the air

enum class Ants { A, Combine, Best };
struct Run {
  int frames = 0;          // frames the decoder delivered
  double worst = 1, mean = 0;  // of those, the share of cells equal to the frame sent that they are nearest
  hdz::Status st{};
  hdz::Osd link{};         // the data link, as the decoder had it at the end
  uint64_t switches = 0;   // Best: changes of antenna
  int other_mode = 0;      // frames delivered in another mode than the transmitter's
  std::vector<double> each;  // each frame's share of cells right, as worst and mean have them
};

// What a transmitter has sent, to hold the decoder's frames against: each frame's cells, made as the decoder gets
// that far.
struct Sent {
  const hdztx::Transmitter &tx;
  std::vector<std::vector<uint8_t>> frames = {};
  // The share of a decoded frame's cells (of its mode's stream) equal to the sent frame it is nearest.
  double nearest(const uint8_t *cells, size_t n, const hdz::Mode &mode) {
    while (int(frames.size()) < tx.frames_begun()) frames.push_back(tx.cells_of(int(frames.size())));
    double best = 0;
    for (const auto &s : frames) {
      size_t eq = 0;
      for (size_t i = 0; i < n && i < s.size(); i++) eq += cells[i] == s[i];
      best = std::max(best, double(eq) / double(mode.stream()));
    }
    return best;
  }
};

// `seconds` of the transmitter through the decoder, as the radio runs it: whole banks (16 384 samples) at a time,
// each antenna's samples as the bank unpacks them, the decoder told where the channel is (decoder_offset_hz).
static Run decode(const hdztx::Options &o, double seconds, Ants ants = Ants::A, double decoder_offset_hz = NAN) {
  hdztx::Transmitter tx(o);
  const bool two = ants != Ants::A;
  hdz::FrontEnd fe(std::isnan(decoder_offset_hz) ? o.offset_hz : decoder_offset_hz, 8, ants == Ants::Combine ? 2 : 1,
                   o.mode->band);
  hdz::AntennaPrep prep;
  hdz::AntennaSelect sel;
  Run r;
  Sent sent{tx};
  double sum = 0;
  const auto on_frame = [&](const uint8_t *cells, size_t n, const hdz::Mode &mode, int, int) {
    const double best = sent.nearest(cells, n, mode);
    r.other_mode += &mode != &tx.mode();
    r.each.push_back(best);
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
  r.link = fe.osd();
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
  CHECK(r.st.mode == &hdz::k720p60 && r.other_mode == 0);  // (its header goes on to symbol 18, as a real VTX's)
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
    fe.push(x.data(), 16384, [&](const uint8_t *, size_t, const hdz::Mode &, int, int) { frames++; });
  }
  CHECK(frames == 0);
  CHECK(!fe.status().locked);
}

// Two antennas through fades: each fades out (40 dB down for 40 ms, 5 ms in and out) while the other holds. Antenna A
// alone loses the frames of its fades and the re-lock after each, and gives none of them as noise (FrontEnd: a frame
// of noise alone is not given); combined, carrier by carrier, nothing after the first lock is lost.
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
  CHECK(a.worst >= 0.99);  // (the decoder kepyur's fix 66ecb98 came with gave the frames its fades spoiled: 0.11)
}

// A weak signal: 8 dB over the noise in each mode, where the decoder before kepyur's fix (66ecb98) no longer told the
// headers from the picture's symbols, or took the header's kind inside the picture for picture (in a second 38 of 60
// frames in 720p60, 15 of 90 in 540p90 crop, 12 of 30 in 1080p30, 15 to 30 % of their cells right). Every frame comes
// after the lock, and none has its cells moved by a symbol: as right as the noise lets a frame be (0.54 of the cells),
// none under 0.5. (The modes whose header's length was not measured after their first six frames: the front end
// learns where their picture begins from five, and until then noise can take one of their header's symbols after the
// 13 for a picture symbol.)
static void a_weak_signal() {
  for (const hdz::Mode *m : hdz::kModes) {
    hdztx::Options o;
    o.mode = m;
    o.offset_hz = 1e6;
    o.snr_db = 8;
    o.status = hdztx::vtx_byte(*m);
    const double secs = m == &hdz::k1080p30 ? 1.0 : 0.5;
    const Run r = decode(o, secs, Ants::A);
    const int sent = int(secs * m->fps());
    show((std::string(m->name) + ", 8 dB").c_str(), r);
    CHECK(r.frames >= sent - 6);  // (the lock, and the first frames that settle the mode or the status packets)
    const size_t warm = hdz::ModeReader::tells(*m) ? 0 : std::min<size_t>(6, r.each.size());
    const double worst = r.each.size() > warm ? *std::min_element(r.each.begin() + long(warm), r.each.end()) : 0;
    CHECK(worst >= 0.5 && r.mean >= 0.5);
    CHECK(r.other_mode == 0 && r.st.mode == m);
  }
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
  // (that the scan's plan sees every channel's middle, the Lowband's too, is kp_scan_tests')
}

// The channels a scan tries, from its band picture (hdz_tries, over the radio's band: Sweep::kBandLo..kBandHi). An
// HDZero VTX on R4, seen by the steps around it: R4 is tried, with the level its middle stood at; one on L3 likewise,
// in the low band's steps. Channels the scan saw with nothing wide on them are not; those it saw nothing of are, with
// no level.
static void hdz_tries_from_the_band_picture() {
  BandMap map(5300e6, 6000e6, 0.5e6);
  const auto steps = [&](double from, double to, double vtx) {
    for (double centre = from; centre <= to; centre += 20e6) {
      std::vector<float> db(1024, 0.f);
      for (int i = 0; i < 1024; i++)
        if (std::fabs(centre + (i - 512) * 40e6 / 1024 - vtx) < 11.5e6) db[i] = 20;
      map.add(db, 40e6, centre, 16.5e6, 1000);  // +-16.5 MHz of each step: ScanPlan::kEdge
    }
  };
  steps(5730e6, 5810e6, 5769e6);  // R4
  steps(5410e6, 5470e6, 5436e6);  // L3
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
  CHECK(tried("L3") && tried("L3")->ch.hz == 5436e6 && std::fabs(tried("L3")->level_db - 20) < 3);
  CHECK(!tried("L2") && !tried("L4"));  // 37 MHz away, seen by the same steps
  CHECK(tried("L1") && tried("L1")->level_db == 0 && tried("L8") && tried("L8")->level_db == 0);
  for (size_t i = 1; i < tries.size(); i++) CHECK(tries[i - 1].ch.hz < tries[i].ch.hz);  // in kHdzChannels' order
  CHECK(hdz_tries(BandMap(5300e6, 6000e6, 0.5e6)).size() == kHdzChannels.size());  // nothing seen at all: every one
}

// The scan's try of a channel (hdz_scan.h try_hdz), on what a scan's step captures of it (kHdzCapture of 12-bit samples,
// the hardware centre on the 5 MHz grid): the VTX's channel gives its pilot; its neighbour 6 MHz away (F4 beside R5,
// the nearest two of HDZero's channels) and noise alone give none.
static void the_scans_try() {
  const auto capture = [](double offset_hz, double snr_db, const hdz::Mode &mode = hdz::k720p60) {
    hdztx::Options o;
    o.mode = &mode;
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
  // a VTX in 540p90 crop or 1080p30 is found the same way (the lock is the carriers', whatever the frames)
  const std::optional<Pilot> p90 = try_hdz({{"R5", 5806e6}, 28.f}, capture(1e6, 30, hdz::k540p90crop), 5805e6, 1234);
  CHECK(p90 && p90->kind == Kind::Hdz && p90->mhz == 5806);
  const std::optional<Pilot> p30 = try_hdz({{"R5", 5806e6}, 28.f}, capture(1e6, 30, hdz::k1080p30), 5805e6, 1234);
  CHECK(p30 && p30->kind == Kind::Hdz && p30->mhz == 5806);
}

// A clean signal in 540p90 crop: after the lock and the frames that settle the mode, every frame comes, 90 a second,
// cell for cell as sent, its last units from the next frame's first symbols.
static void a_clean_540p90_signal() {
  hdztx::Options o;
  o.mode = &hdz::k540p90crop;
  o.offset_hz = 1e6;
  o.snr_db = 35;
  const Run r = decode(o, 0.3, Ants::A);
  show("540p90 crop, clean", r);
  CHECK(r.frames >= 22);  // 27 sent in 0.3 s
  CHECK(r.worst >= 0.999);
  CHECK(r.other_mode == 0);
  CHECK(r.st.locked && r.st.mode == &hdz::k540p90crop);
  CHECK(r.st.evm_db < -22);  // (720p60's -26: a sixth of 540p90's symbols are the header's, of more power)
  // and with both antennas combined, and through a 25 ppm clock
  o.clock_ppm = 25, o.snr_db = 25;
  const Run c = decode(o, 0.3, Ants::Combine);
  show("540p90 crop, two antennas, 25 ppm", c);
  CHECK(c.frames >= 22 && c.worst >= 0.999 && c.other_mode == 0 && c.st.mode == &hdz::k540p90crop);
}

// A clean signal in 1080p30: likewise, 30 frames a second in units of 54 cells, each one's last units from the next
// frame's symbol 2.
static void a_clean_1080p30_signal() {
  hdztx::Options o;
  o.mode = &hdz::k1080p30;
  o.offset_hz = 1e6;
  o.snr_db = 35;
  const Run r = decode(o, 0.6, Ants::A);
  show("1080p30, clean", r);
  CHECK(r.frames >= 13);  // 18 sent in 0.6 s
  CHECK(r.worst >= 0.999);
  CHECK(r.other_mode == 0);
  CHECK(r.st.locked && r.st.mode == &hdz::k1080p30);
  CHECK(r.st.evm_db < -24);
  o.clock_ppm = 25, o.snr_db = 25;
  const Run c = decode(o, 0.6, Ants::Combine);
  show("1080p30, two antennas, 25 ppm", c);
  CHECK(c.frames >= 13 && c.worst >= 0.999 && c.other_mode == 0 && c.st.mode == &hdz::k1080p30);
}

// Low latency (FrontEnd::set_strips): a frame's rows in strips, each with its own rows' cells as soon as those are in,
// down the picture without gaps or overlaps; put together they are the whole-frame front end's frames, cell for cell,
// in each mode; and so they are with the strips switched on and off anywhere in a frame (as the setting can be).
static void strips_add_up() {
  constexpr int kRows = 10;
  for (const hdz::Mode *m : hdz::kModes) {
    hdztx::Options o;
    o.mode = m;
    o.offset_hz = 1e6;
    o.snr_db = 30;
    o.status = hdztx::vtx_byte(*m);  // (the modes the frames do not tell)
    hdztx::Transmitter tx(o);
    hdz::FrontEnd whole(1e6, 8, 1, m->band), strips(1e6, 8, 1, m->band), switched(1e6, 8, 1, m->band);
    strips.set_strips(kRows);
    std::vector<std::vector<uint8_t>> frames[3];  // whole, strips, switched
    struct Join {  // a frame put together from its strips
      std::vector<uint8_t> cells;
      int next_row = 0, parts = 0, gaps = 0, short_strips = 0, odd_cells = 0;
    } join[2];
    const auto on_whole = [&](const uint8_t *cells, size_t n, const hdz::Mode &, int row0, int row1) {
      CHECK(row0 == 0 && row1 == m->rows);
      frames[0].emplace_back(cells, cells + n);
    };
    const auto joining = [&](int k) {
      return [&, k](const uint8_t *cells, size_t n, const hdz::Mode &mode, int row0, int row1) {
        Join &j = join[k];
        j.cells.insert(j.cells.end(), cells, cells + n);
        j.parts++;
        j.gaps += row0 != j.next_row;
        j.short_strips += row1 < mode.rows && row1 - row0 != kRows;
        j.odd_cells += row1 < mode.rows && n != (row1 - row0) * mode.row_cells();  // (a strip's cells are its rows')
        j.next_row = row1 == mode.rows ? 0 : row1;
        if (row1 == mode.rows) frames[1 + k].push_back(std::move(j.cells)), j.cells.clear();
      };
    };
    const hdz::FrontEnd::FrameFn on_strips = joining(0), on_switched = joining(1);
    std::mt19937 rng(5);
    constexpr size_t kChunk = 4096;  // (a chunk at a time: the switch can fall anywhere in a frame)
    std::vector<int16_t> a(2 * kChunk);
    const double seconds = m == &hdz::k1080p30 ? 0.6 : 0.3;
    for (size_t done = 0; done < size_t(seconds * hdztx::kFs); done += kChunk) {
      tx.next(a.data(), nullptr, kChunk);
      whole.push(a.data(), kChunk, on_whole);
      strips.push(a.data(), kChunk, on_strips);
      switched.set_strips(rng() % 3 ? kRows : 0);
      switched.push(a.data(), kChunk, on_switched);
    }
    if (g_verbose)
      std::printf("strips, %s: %zu frames whole, %zu from %d strips, %zu from %d with the strips switched\n", m->name,
                  frames[0].size(), frames[1].size(), join[0].parts, frames[2].size(), join[1].parts);
    CHECK(frames[0].size() >= 13);  // (13 frames of 1080p30 in 0.6 s, 18 of 720p60 in 0.3 s, 27 of 540p90 crop)
    CHECK(whole.status().mode == m);
    CHECK(frames[1] == frames[0]);
    CHECK(frames[2] == frames[0]);
    CHECK(join[0].parts >= int(frames[0].size()) * (m->rows / kRows));
    CHECK(join[0].gaps == 0 && join[0].short_strips == 0 && join[1].gaps == 0);
    CHECK(join[0].odd_cells == 0 && join[1].odd_cells == 0);
  }
}

// How the VTX's mode is settled from what its frames say (mode.h ModeVote): 720p60 for a start, another mode from a
// fresh one's first frames at once, from a settled one only by MODE_CHANGE more frames for it than against, so a
// burst of misread frames moves nothing; each other mode counted apart.
static void the_modes_vote() {
  const hdz::Mode &a = hdz::k720p60, &b = hdz::k540p90crop, &c = hdz::k1080p30;
  const auto tell = [](hdz::ModeVote &v, const hdz::Mode &m, int times) {  // how often that changed the mode
    int changes = 0;
    for (int i = 0; i < times; i++) changes += v.told(m);
    return changes;
  };
  hdz::ModeVote v;
  CHECK(&v.mode() == &a);
  CHECK(tell(v, b, hdz::MODE_FIRST - 1) == 0 && &v.mode() == &a);
  CHECK(v.told(b) && &v.mode() == &b);
  // settled: ten headers misread leave it, and count for nothing once as many right ones have followed
  CHECK(tell(v, a, 10) == 0 && tell(v, b, 10) == 0);
  CHECK(tell(v, a, hdz::MODE_CHANGE - 1) == 0 && &v.mode() == &b);
  CHECK(tell(v, c, hdz::MODE_CHANGE - 1) == 0 && &v.mode() == &b);  // (two others, each short of a change)
  CHECK(v.told(a) && &v.mode() == &a);  // the VTX was set to another mode
  // a fresh one whose first headers say 720p60 is settled on it: as many of another mode no longer move it ...
  hdz::ModeVote agreed;
  CHECK(tell(agreed, a, hdz::MODE_FIRST) == 0 && tell(agreed, b, hdz::MODE_FIRST) == 0 && &agreed.mode() == &a);
  // ... unless the lock broke among them: those were not headers in a row
  hdz::ModeVote broken;
  tell(broken, a, hdz::MODE_FIRST - 1), broken.stream_broken(), tell(broken, a, 1);
  CHECK(tell(broken, b, hdz::MODE_FIRST) == 1 && &broken.mode() == &b);
}

// What a frame says of the mode is a vote only where its frame ends (mode.h VtxMode): when the next header comes a
// frame of that mode after its own. Frames begun at false headers in 540p90 crop's long run read as 1080p30, and their
// next header comes a 540p90 crop frame later: they settle nothing.
static void a_reading_votes_where_its_frame_ends() {
  const hdz::Mode &p60 = hdz::k720p60, &crop = hdz::k540p90crop, &p30 = hdz::k1080p30;
  // the first symbols of a frame of mode `of`, as the front end classes them, read by v: does it say v's mode?
  const auto read = [](hdz::VtxMode &v, const hdz::Mode &of) {
    bool agrees = true;
    for (int s = 0; s <= hdz::ModeReader::LONG_TO; s++) agrees &= v.symbol(s, s >= hdztx::header_end(of));
    return agrees;
  };
  // n frames of mode `of`, the next frame begun `gap` symbols after each: how often that changed v's mode
  const auto frames = [&](hdz::VtxMode &v, const hdz::Mode &of, int n, int gap, bool header_seen = true) {
    int changes = 0;
    for (int i = 0; i < n; i++) read(v, of), changes += v.frame_begins(header_seen, uint64_t(gap));
    return changes;
  };
  hdz::VtxMode v;
  CHECK(&v.mode() == &p60 && !v.agreed());
  CHECK(read(v, p60) && v.agreed());  // a frame of the mode it has
  v.frame_begins(true, uint64_t(p60.frame));
  CHECK(!read(v, crop) && !v.agreed());  // one of another: no picture of this mode
  v.frame_begins(true, 0);
  // read as 1080p30, the next header where a 540p90 crop frame ends: no votes, however many
  CHECK(frames(v, p30, 2 * hdz::MODE_FIRST, crop.frame) == 0 && &v.mode() == &p60);
  // nor when the next frame was begun on schedule, its header not seen
  CHECK(frames(v, p30, 2 * hdz::MODE_FIRST, p30.frame, false) == 0 && &v.mode() == &p60);
  // the next header where a 1080p30 frame ends, a long one too: the first MODE_FIRST of them settle the mode
  CHECK(frames(v, p30, hdz::MODE_FIRST - 1, p30.frame) == 0 && &v.mode() == &p60);
  CHECK(frames(v, p30, 1, p30.frame + 1) == 1 && &v.mode() == &p30);
  CHECK(read(v, p30) && v.agreed());
  // what a frame said waits for the next header only while the frames come one after the other
  v.stream_broken();
  CHECK(!v.agreed() && !v.frame_begins(true, uint64_t(p30.frame)));
}

// How a symbol's kind is told (symbol_kind.h). The line between picture symbols and the header's kind follows the
// noise, by the median of the last symbols' shares of cells on the inner points: at 8 dB the header's kind have 0.141
// there, over the fixed line of 0.1, and 540p90 crop's header is 52 of them in a row, which must not become the
// median. And a symbol under the noise's line is a picture symbol all the same (a fade's) unless it is louder than the
// symbols around it, as the header's kind are.
static void the_kinds_of_symbol() {
  constexpr int kLook = 15;  // (the front end's, with its channel window of 8 pilot cycles)
  hdz::SymbolKinds k(kLook);
  uint64_t s = 0;
  const auto pictures = [&](int n, float share) {  // n symbols with that share: how many are picture symbols
    int got = 0;
    for (int i = 0; i < n; i++) got += k.picture(s++, share);
    return got;
  };
  CHECK(pictures(200, 0.258f) == 200 && pictures(52, 0.003f) == 0 && pictures(200, 0.258f) == 200);  // clean
  CHECK(pictures(hdz::SymbolKinds::WIN, 0.327f) == hdz::SymbolKinds::WIN);                          // 8 dB
  CHECK(pictures(52, 0.141f) == 0 && pictures(200, 0.327f) == 200 && pictures(1, 0.141f) == 0);
  CHECK(hdz::SymbolKinds::noise_alone(0.43f) && !hdz::SymbolKinds::noise_alone(0.37f));
  // symbols as they come, each asked about kLook later (as the front end equalizes them): all as loud as each other
  // but the 50th
  bool first = true, quiet = false, under_fixed = true, loud = true;
  for (uint64_t sym = 0; sym <= 60 + kLook; sym++) {
    k.came(sym, sym == 50 ? 1.2f : 1.0f);
    if (sym == 1 + kLook) first = k.faded_picture(1, 0.15f);  // (not known: nothing came two before it)
    if (sym == 40 + kLook) quiet = k.faded_picture(40, 0.15f), under_fixed = k.faded_picture(40, 0.05f);
    if (sym == 50 + kLook) loud = k.faded_picture(50, 0.15f);
  }
  CHECK(quiet && !under_fixed && !loud && !first);
  CHECK(k.faded_picture(60, 0.15f));
  k.reset();  // a new run of symbols: none of those came in it
  CHECK(!k.faded_picture(60, 0.15f));
}

// A VTX whose pilot changes its mode: 720p60, then 540p90 crop, then 1080p30, then 720p60 again, each a fresh
// transmitter (the VTX starts its stream again). The fresh front end takes the first mode at once; each change takes
// 60 frames of the new mode (a second or two: mode.h ModeVote), after which every frame comes in it; no frame is ever
// delivered in the wrong mode. (The frame under way when the stream changes may end before the new stream's first
// header and come out of both streams: the one frame a restarted stream can cost, whatever the mode. It is left
// out.)
static void a_vtx_that_changes_mode() {
  hdz::FrontEnd fe(1e6);
  struct Seg { const hdz::Mode *mode; double seconds; int frames = 0, wrong = 0; double worst = 1; bool first = true; };
  Seg segs[] = {{&hdz::k720p60, 0.3}, {&hdz::k540p90crop, 1.2}, {&hdz::k1080p30, 2.5}, {&hdz::k720p60, 1.4}};
  constexpr size_t kBank = 16384;
  std::vector<int16_t> a(2 * kBank);
  for (Seg &seg : segs) {
    hdztx::Options o;
    o.mode = seg.mode;
    o.offset_hz = 1e6;
    o.snr_db = 35;
    o.seed = 7 + uint64_t(&seg - segs);
    hdztx::Transmitter tx(o);
    Sent sent{tx};
    const auto on_frame = [&](const uint8_t *cells, size_t n, const hdz::Mode &mode, int, int) {
      const double best = sent.nearest(cells, n, mode);
      const bool straddles = seg.first && &seg != segs;  // (the old stream's frame under way)
      seg.first = false;
      if (straddles) return;
      seg.frames++, seg.wrong += &mode != seg.mode;
      seg.worst = std::min(seg.worst, best);
    };
    for (size_t done = 0; done < size_t(seg.seconds * hdztx::kFs); done += kBank) {
      tx.next(a.data(), nullptr, kBank);
      fe.push(a.data(), kBank, on_frame);
    }
    const int sent_n = int(seg.seconds * seg.mode->fps());
    if (g_verbose)
      std::printf("mode change, %s: %d frames of %d sent, %d in the wrong mode, worst %.4f\n", seg.mode->name,
                  seg.frames, sent_n, seg.wrong, seg.worst);
    if (&seg == segs) {
      CHECK(seg.frames >= sent_n - 5);  // the lock, and the first headers
    } else {
      // 60 frames of the new mode not delivered, and a few more at 1080p30, whose 60 take 2 s: the lock goes every
      // 0.5 s without a picture (FrontEnd::NO_FRAME), and the first frame after it has no header before it to vote
      CHECK(seg.frames >= sent_n - 70 && seg.frames <= sent_n - 55);
    }
    CHECK(seg.wrong == 0);
    CHECK(seg.worst >= 0.999);
  }
  CHECK(fe.status().mode == &hdz::k720p60);
}

// A burst of misread headers: a VTX in 540p90 crop whose signal fades over the frames' symbols 19 to 26 ten times in a
// row (the header itself seen, its run of the header's kind gone where the mode is read: it reads as 720p60, and
// the 13 or more that follow look like another header). Those ten frames go, the mode stays, and every frame after
// them comes. The same in 1080p30, whose run goes on to symbol 34. (A fade over 43 to 50, where 1080p30's picture
// tells it from 540p90 crop, is in its picture: noise has picture points, so the frame reads as 1080p30 and comes
// with the fade's damage in it, as any frame faded in its picture does.)
static void a_burst_of_misread_headers() {
  struct Case { const hdz::Mode *m; int first; double seconds; };  // ten frames from `first` faded
  for (const Case &k : {Case{&hdz::k540p90crop, 40, 0.8}, Case{&hdz::k1080p30, 8, 1.0}}) {
    const hdz::Mode &m = *k.m;
    hdztx::Options o;
    o.mode = &m;
    o.offset_hz = 1e6;
    o.snr_db = 30;
    const auto sym_s = [&](int64_t f, int s) {  // when symbol s of frame f starts (every long_every-th one longer)
      return double(m.frame * f + f / m.long_every + s) * hdz::T / 27e6;
    };
    o.fade_a = [&](double t) {
      for (int f = k.first; f < k.first + 10; f++)
        if (t >= sym_s(f, 19) && t < sym_s(f, 27)) return 0.001;
      return 1.0;
    };
    const Run r = decode(o, k.seconds, Ants::A);
    const int sent = int(k.seconds * m.fps());  // 72, 30
    show((std::string(m.name) + ", ten headers misread").c_str(), r);
    CHECK(r.st.mode == &m && r.other_mode == 0);
    CHECK(r.frames >= sent - 10 - 5 && r.frames <= sent - 10);
    CHECK(r.worst >= 0.999);
  }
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
  const int W = hdz::k720p60.w, H = hdz::k720p60.h;  // (a 720p60 picture)
  std::vector<uint8_t> pic(size_t(W) * H * 4, 9);
  p.draw(osd, pic.data(), W, H);
  CHECK(std::all_of(pic.begin(), pic.end(), [](uint8_t v) { return v == 9; }));  // no font: nothing
  CHECK(!p.set_font(font.data(), fw, fh - 1));
  CHECK(p.set_font(font.data(), fw, fh));
  p.draw(osd, pic.data(), W, H);
  const auto at = [&](int x, int y) { return &pic[(size_t(y) * W + x) * 4]; };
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
  std::vector<uint8_t> pic2(size_t(W) * H * 4, 9);
  p.draw(big, pic2.data(), W, H);
  CHECK(pic2[(size_t(5) * W + 8) * 4] == 1);
  // an empty screen (no OSD row yet): nothing
  std::vector<uint8_t> pic3(size_t(W) * H * 4, 9);
  p.draw(hdz::Osd{}, pic3.data(), W, H);
  CHECK(std::all_of(pic3.begin(), pic3.end(), [](uint8_t v) { return v == 9; }));
}

// The VTX's own word on its mode, the first byte of its status packet (mode.h, kStatusModes: the goggles' bytes), and
// what the front end goes by: a status packet that names a mode the decoder does not take keeps the frames back
// (undecoded_mode; nothing else does: no packet yet, a mode the decoder takes, a byte the goggles do not know), and two
// in a row that name one of the decoder's modes of the front end's band tell it (told_mode).
static void the_vtx_says_its_mode() {
  // the bytes of the modes the decoder takes say them by the decoder's own names (which is how they count as taken),
  // and the goggles know six more
  const auto says = [](uint8_t code, const char *name) {
    const hdz::StatusMode *m = hdz::status_mode(code);
    return m && m->code == code && std::strcmp(m->name, name) == 0;
  };
  CHECK(says(0xAA, hdz::k720p60.name) && says(0x99, hdz::k720p60.name));
  CHECK(says(0x44, hdz::k540p90crop.name) && says(0x77, hdz::k1080p30.name));
  CHECK(says(0x66, "720p50") && says(0xCC, "720p30") && says(0xEE, "540p90") && says(0x55, "960x720p60") &&
        says(0x33, "540p60") && says(0xBB, "1080p24"));
  int known = 0;
  for (int c = 0; c < 256; c++) known += hdz::status_mode(uint8_t(c)) != nullptr;
  CHECK(known == 10);  // and no other byte
  for (const hdz::Mode *m : hdz::kModes) CHECK(hdz::decoder_takes(m->name));
  CHECK(!hdz::decoder_takes("720p50") && !hdz::decoder_takes("1080p24"));

  hdz::Osd link;  // the data link as the front end holds it: no status packet yet
  link.status[0] = 0xBB;
  CHECK(hdz::undecoded_mode(link) == nullptr);
  link.have_status = true;  // a 1080p24 VTX's
  const hdz::StatusMode *u = hdz::undecoded_mode(link);
  CHECK(u && u->code == 0xBB && std::strcmp(u->name, "1080p24") == 0);
  for (uint8_t c : {0xAA, 0x99, 0x44, 0x77, 0xEE, 0x55, 0x33, 0x00, 0x12, 0xFF}) {  // decoded, or not a mode the goggles know
    link.status[0] = c;
    CHECK(hdz::undecoded_mode(link) == nullptr);
  }
  for (uint8_t c : {0x66, 0xCC, 0xBB}) {
    link.status[0] = c;
    CHECK(hdz::undecoded_mode(link) == hdz::status_mode(c));
  }
  // told: two packets in a row, the mode of the front end's band (the narrow band's 540p60 to a narrow front end alone)
  link.status_repeats = 1, link.status[0] = 0x55;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == nullptr);
  link.status_repeats = 2;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == &hdz::k960x720p60 && hdz::told_mode(link, hdz::Band::Narrow) == nullptr);
  link.status[0] = 0xAA;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == &hdz::k720p60);
  link.status[0] = 0x33;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == nullptr && hdz::told_mode(link, hdz::Band::Narrow) == &hdz::k540p60);
  link.status[0] = 0x66;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == nullptr);  // (not decoded: undecoded_mode's)
  for (const hdz::Mode *m : hdz::kModes) {  // the transmitter's bytes, as the VTX's firmware sends them
    link.status[0] = uint8_t(hdztx::vtx_byte(*m));
    CHECK(hdz::told_mode(link, m->band) == m);
  }

  // the shape the goggles show the picture at: the mode's own, or in 720p60 and 960x720p60 the camera's, which the
  // status packet's byte 11 gives (none before a packet, or of a byte they do not know)
  const auto shape = [](const hdz::Mode &m, const hdz::Osd &l) {
    const char *a = hdz::picture_aspect(m, l);
    return std::string(a ? a : "none");
  };
  const hdz::Osd fresh;
  CHECK(shape(hdz::k720p60, fresh) == "none" && shape(hdz::k960x720p60, fresh) == "none");
  CHECK(shape(hdz::k1080p30, fresh) == "16:9");
  for (const hdz::Mode *m : {&hdz::k540p90crop, &hdz::k540p90, &hdz::k540p60}) CHECK(shape(*m, fresh) == "4:3");
  link.status[11] = 0x55;  // a 16:9 camera
  CHECK(shape(hdz::k720p60, link) == "16:9" && shape(hdz::k960x720p60, link) == "16:9");
  CHECK(shape(hdz::k540p90crop, link) == "4:3" && shape(hdz::k540p90, link) == "4:3");  // (the goggles' own)
  link.status[11] = 0xAA;  // a 4:3 one
  CHECK(shape(hdz::k720p60, link) == "4:3" && shape(hdz::k960x720p60, link) == "4:3");
  CHECK(shape(hdz::k1080p30, link) == "16:9");
  link.status[11] = 0x00;
  CHECK(shape(hdz::k720p60, link) == "none" && shape(hdz::k1080p30, link) == "16:9");
}

// The modes the frames do not tell (960x720p60, 540p90: their frames' timing is 720p60's and 540p90 crop's, and their
// headers' length was not measured): with the VTX's status packets every frame comes in the mode they say, cell for
// cell; without them no frame of theirs is shown as the mode the frames' timing would make it. And the narrow band's
// 540p60, to a narrow front end: its one mode.
static void the_modes_the_status_tells() {
  for (const hdz::Mode *m : {&hdz::k960x720p60, &hdz::k540p90, &hdz::k540p60}) {
    hdztx::Options o;
    o.mode = m;
    o.offset_hz = 1e6;
    o.snr_db = 30;
    o.status = hdztx::vtx_byte(*m);
    const double secs = m == &hdz::k540p90 ? 0.4 : 0.5;
    const Run r = decode(o, secs);
    const int sent = int(secs * m->fps());
    show((std::string(m->name) + ", the VTX's status packets").c_str(), r);
    CHECK(r.frames >= sent - 8);  // (the lock, and the first status packets)
    CHECK(r.worst >= 0.999 && r.other_mode == 0 && r.st.mode == m);
    CHECK(r.link.have_status && r.link.status[0] == hdztx::vtx_byte(*m));
    if (m->band == hdz::Band::Narrow) continue;
    o.status = -1;  // no data link: the frames alone
    const Run alone = decode(o, secs);
    show((std::string(m->name) + ", no data link").c_str(), alone);
    CHECK(alone.worst < 0.1 || alone.frames == 0);  // (none of them its picture: they are not laid out as the mode read)
    CHECK(alone.frames <= 2);
  }
}

// The band (band.h) told from the samples before any lock: the transmitter in each band at 30 and 10 dB, both bands'
// cyclic prefixes scored; noise alone and an analog-like tone tell neither. And the probe a watch runs: the other band
// once two stretches in a row show it.
static void the_band_told() {
  constexpr size_t kPairs = hdz::BandProbe::kPairs;
  std::vector<int16_t> a(2 * kPairs);
  const auto at = [&](size_t i) { return std::complex<float>(a[2 * i], a[2 * i + 1]); };
  for (const hdz::Mode *m : {&hdz::k720p60, &hdz::k540p60})
    for (double snr : {30.0, 10.0}) {
      hdztx::Options o;
      o.mode = m;
      o.offset_hz = 1e6;
      o.snr_db = snr;
      hdztx::Transmitter tx(o);
      tx.next(a.data(), nullptr, kPairs);
      const double wide = hdz::prefix_score(kPairs, hdz::Band::Wide, at), narrow = hdz::prefix_score(kPairs, hdz::Band::Narrow, at);
      if (g_verbose) std::printf("band: %s at %.0f dB, scores wide %.3f narrow %.3f\n", m->name, snr, wide, narrow);
      CHECK(hdz::band_shown(kPairs, at) == m->band);
      hdz::BandProbe probe;  // a watch of the other band: moved after the second stretch
      const hdz::Band other = hdz::other(m->band);
      CHECK(probe.check(other, a.data()) == other);
      CHECK(probe.check(other, a.data()) == m->band);
      CHECK(probe.check(m->band, a.data()) == m->band);  // and a watch of its own band stays
      // the same as a watch hands it its banks (8192 pairs each, these samples over and over): a stretch, a quarter of
      // a second let by, the second stretch
      hdz::BandProbe watch;
      hdz::Band watched = other;
      size_t pushed = 0;
      while (watched == other && pushed < 2 * kPairs + 2 * hdz::BandProbe::kEvery) {
        watched = watch.push(watched, &a[2 * (pushed % kPairs)], nullptr, 8192);
        pushed += 8192;
      }
      CHECK(watched == m->band && pushed > kPairs + hdz::BandProbe::kEvery &&
            pushed <= 2 * kPairs + hdz::BandProbe::kEvery + 8192);
    }
  std::mt19937 rng(7);
  std::normal_distribution<double> nd(0, 40);
  for (auto &v : a) v = int16_t(std::lround(nd(rng)) * 16);
  CHECK(!hdz::band_shown(kPairs, at));
  for (size_t i = 0; i < kPairs; i++)  // a tone 2 MHz off, over the noise
    a[2 * i] = int16_t(a[2 * i] + 3000 * std::cos(2 * M_PI * 2e6 / 40e6 * double(i))),
    a[2 * i + 1] = int16_t(a[2 * i + 1] + 3000 * std::sin(2 * M_PI * 2e6 / 40e6 * double(i)));
  CHECK(!hdz::band_shown(kPairs, at));
}

// ... and the decoder on a VTX that says so (the transmitter's data link: its status packet, whatever its frames
// are). One that names the mode its frames are in has every frame given; one that names a mode the decoder does not
// take has none given from the first packet on, and those are counted.
static void a_vtx_that_says_a_mode_not_decoded() {
  hdztx::Options o;
  o.offset_hz = 1e6;
  o.status = 0xAA;  // 720p60, as its frames are
  const Run said = decode(o, 0.5);
  show("status 720p60", said);
  CHECK(said.link.have_status && said.link.status[0] == 0xAA && said.link.packets >= 50 && said.link.bad == 0);
  CHECK(said.frames >= 27 && said.worst >= 0.999 && said.st.held == 0);  // 30 sent in 0.5 s
  o.status = 0xBB;  // 1080p24
  const Run kept = decode(o, 0.5);
  show("status 1080p24", kept);
  CHECK(kept.link.have_status && kept.link.status[0] == 0xBB && kept.link.bad == 0);
  CHECK(kept.st.locked && kept.st.mode == &hdz::k720p60);  // the front end goes on as before: its frames are whole
  CHECK(kept.frames <= 2);                                  // (those before the first packet)
  CHECK(kept.st.held >= 25 && kept.st.frames == uint64_t(kept.frames) + kept.st.held);
}

int main(int argc, char **argv) {
  g_verbose = argc > 1 && std::strcmp(argv[1], "-v") == 0;
  the_carriers();
  the_frames_room();
  the_picture();
  the_osd_in_the_picture();
  the_vtx_says_its_mode();
  hdz_channels_worth_trying();
  hdz_tries_from_the_band_picture();
  the_scans_try();
  the_modes_vote();
  a_reading_votes_where_its_frame_ends();
  the_kinds_of_symbol();
  a_clean_signal();
  a_clean_540p90_signal();
  a_clean_1080p30_signal();
  strips_add_up();
  a_vtx_that_says_a_mode_not_decoded();
  the_modes_the_status_tells();
  the_band_told();
  a_vtx_that_changes_mode();
  a_burst_of_misread_headers();
  an_off_clock_and_noise();
  a_weak_signal();
  nothing_there();
  two_antennas_combined_through_fades();
  the_better_antenna();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
