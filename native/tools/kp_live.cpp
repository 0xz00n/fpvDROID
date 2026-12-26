// kp_live: fpvDROID's radio (scan / watch / stream test) on the desktop with the adapter plugged in.
//   kp_live --scan [--frames]               scan, then watch the strongest pilot
//   kp_live --watch 5769 [--frames]         watch one frequency (MHz); --hdz: as HDZero (960 x 720 frames)
//   kp_live --test 1 60                     stream test: rate_sel (1 = 40 MS/s, 2 = 20 MS/s), seconds
//   kp_live --sweep 5635 5955               the spectrum page's sweep (MHz): the band picture every second
//   options: --offset-tune (hardware centre beside the pilot), --diversity (antennas A + B combined; their numbers
//   printed every second), --best (the cleaner of A and B alone, the same numbers), --msps 20 (watch at 20 MS/s
//   instead of 40), --no-fallback (a 40 MS/s watch stays at 40 however it holds: the app's 40, not its Auto),
//   --comb (comb filter), --smooth (lines), --hold-torn (lines torn by interference; --hold-frames N: for N
//   frames in a row at most, 0 to 2, where --hold-torn is 2), --auto-levels (auto levels),
//   --noise-filter (noise filter), --follow (weak signal recovery),
//   --record SECONDS PREFIX (the watched stream as the app's IQ capture has it: PREFIX.pk48, .json and .seq)
//   ... --frames | ffplay -f rawvideo -pixel_format rgb0 -video_size 720x484 -framerate 60 -fflags nobuffer -i -
//   (HDZero: -video_size 960x720; a scan may watch either, and --frames writes what it watches)
//   KP_HDZ_PIN=1|0 puts HDZero's front-end thread on the fastest core always / never (radio.h set_hdz_pin)
//   KP_HDZ_FLOATS=16|32: what HDZero's work on the samples and the blocks' inverse DCT count in (dsp/hdz/arithmetic.h;
//   by default the machine's)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "examples/binary_stdio.h"
#include "log.h"
#include "radio.h"
#include "arithmetic.h"

using namespace kp;
static std::atomic<bool> g_stop{false};

int main(int argc, char **argv) {
  std::string mode = "scan";
  double mhz = 5769, secs = 60, lo = 5635, hi = 5955;
  int rate = 1, watch_rate = 1;
  bool frames = false, offset = false, may_fall_back = true;
  double record_s = 0;
  std::string record_to;
  Kind kind = Kind::Analog;
  Diversity diversity = Diversity::Off;
  PictureOpts pic;
  for (int i = 1; i < argc; i++) {
    const std::string k = argv[i];
    if (k == "--scan") mode = "scan";
    else if (k == "--watch" && i + 1 < argc) { mode = "watch"; mhz = std::atof(argv[++i]); }
    else if (k == "--test" && i + 2 < argc) { mode = "test"; rate = std::atoi(argv[++i]); secs = std::atof(argv[++i]); }
    else if (k == "--sweep" && i + 2 < argc) { mode = "sweep"; lo = std::atof(argv[++i]); hi = std::atof(argv[++i]); }
    else if (k == "--frames") frames = true;
    else if (k == "--hdz") kind = Kind::Hdz;
    else if (k == "--offset-tune") offset = true;
    else if (k == "--diversity") diversity = Diversity::Combine;
    else if (k == "--best") diversity = Diversity::Best;
    else if (k == "--msps" && i + 1 < argc) watch_rate = std::atoi(argv[++i]) == 20 ? 2 : 1;
    else if (k == "--no-fallback") may_fall_back = false;
    else if (k == "--comb") pic.comb = true;
    else if (k == "--smooth") pic.smooth_lines = true;
    else if (k == "--hold-torn") pic.hold_frames = 2;  // (as the app comes)
    else if (k == "--hold-frames" && i + 1 < argc)
      pic.hold_frames = static_cast<uint8_t>(std::clamp(std::atoi(argv[++i]), 0, 2));
    else if (k == "--auto-levels") pic.auto_levels = true;
    else if (k == "--noise-filter") pic.noise_filter = true;
    else if (k == "--follow") pic.follow_carrier = true;
    else if (k == "--strips") pic.strips = true;  // low latency (the app's Vsync off): pictures in strips
    else if (k == "--record" && i + 2 < argc) { record_s = std::atof(argv[++i]); record_to = argv[++i]; }
    else if (k == "-v") set_log_debug(true);
    else {
      std::fprintf(
          stderr,
          "usage: kp_live [--scan | --watch MHZ [--hdz] | --test RATE_SEL SECONDS | --sweep LO HI] [--frames] [-v]\n"
          "        [--offset-tune] [--diversity | --best] [--msps 20|40] [--no-fallback] [--comb] [--smooth]\n"
          "        [--hold-torn | --hold-frames N] [--auto-levels] [--noise-filter] [--follow] [--strips]\n"
          "        [--record SECONDS PREFIX]\n");
      return 2;
    }
  }
  if (frames) binary_stdio();
  std::signal(SIGINT, [](int) { g_stop = true; });
  std::signal(SIGTERM, [](int) { g_stop = true; });
#ifdef SIGPIPE  // (Windows has none)
  std::signal(SIGPIPE, [](int) { g_stop = true; });
#endif
  Radio radio([&](const Frame &f) {
    if (frames && f.finished()) {  // (with --strips: once a picture's last strip is in)
      std::fwrite(f.data, 1, static_cast<size_t>(f.width) * f.height * 4, stdout);
      std::fflush(stdout);
    }
  });
  // the radio's debug switches (radio.h), as environment variables here: read once, before the radio has any threads
  if (const char *e = std::getenv("KP_CONCEAL")) radio.set_conceal(*e != '0');
  if (const char *e = std::getenv("KP_FAST_CPUS")) radio.set_fast_cores(*e != '0');
  if (const char *e = std::getenv("KP_APP_GAIN")) radio.set_app_gain(*e != '0');
  for (const DecoderHelp &h : kDecoderHelps)
    if (const char *e = std::getenv(h.name)) radio.set_decoder_help(h.name, *e != '0');
  if (const char *e = std::getenv("KP_DC")) radio.set_blind_spot_repair_debug(*e != '0');
  if (const char *e = std::getenv("KP_HDZ_PIN")) radio.set_hdz_pin(std::atoi(e));
  if (const char *e = std::getenv("KP_HDZ_FLOATS"))
    hdz::set_default_arithmetic(std::string(e) == "16" ? hdz::Arithmetic::Half : hdz::Arithmetic::Float);
  try {
    radio.open(-1);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "open failed: %s\n", e.what());
    return 1;
  }
  radio.set_offset_tuning(offset);
  radio.set_diversity(diversity);
  radio.set_picture(pic);
  radio.set_watch_rate(watch_rate, may_fall_back);
  if (mode == "scan") radio.scan();
  else if (mode == "watch") radio.watch(mhz * 1e6, kind);
  else if (mode == "sweep") radio.sweep(lo * 1e6, hi * 1e6);
  else radio.stream_test(rate, secs);
  if (record_s > 0) radio.record(record_s, record_to);
  const auto t0 = std::chrono::steady_clock::now();
  while (!g_stop) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    const std::string st = radio.status_json();
    std::fprintf(stderr, "%s\n", st.c_str());
    if (mode == "sweep") std::fprintf(stderr, "spectrum: %s\n", radio.spectrum_json(lo * 1e6, hi * 1e6).c_str());
    // (the analog combiner's numbers: an HDZero watch has its antennas in the status, under "hdz")
    if (diversity != Diversity::Off && st.find("\"kind\":\"hdzero\"") == std::string::npos) {
      const auto c = radio.combine_status();
      std::fprintf(stderr, "antennas: %s snr A %.1f B %.1f out %.1f dB, B share %.2f, A faded %.3f (rescued %.2f), "
                   "coherence %.2f, B ahead by %d samples (%s)", diversity_name(c.mode), c.s.snr_a_db, c.s.snr_b_db,
                   c.s.snr_c_db, c.s.b_share, c.s.a_fade, c.s.rescued, c.s.coherence, c.s.lag,
                   c.s.lag_measured ? "measured" : "none measured yet");
      if (c.mode == Diversity::Best) std::fprintf(stderr, ", on %c, %u changes", c.s.active ? 'B' : 'A', c.s.switches);
      std::fprintf(stderr, "\n");
    }
    if (mode == "test" && st.find("\"done\":true") != std::string::npos) break;
    if (mode == "test" && std::chrono::steady_clock::now() - t0 > std::chrono::duration<double>(secs + 30)) break;
  }
  radio.close();
  return 0;
}
