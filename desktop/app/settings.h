// fpvDROID desktop: everything the menu sets, kept across launches. The Android app's Settings.kt: the same keys, defaults
// and ranges (tests/settings_tests.cpp reads that file and says what is missing here), without what only a phone has, and
// with what only a window has.
#pragma once
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>


namespace kp::desk {

enum class DiversityChoice { Best, Combine };        // in the Signal tab's order; the radio's codes: 2, 1
enum class InfoDetail { None, Minimal, Full };
enum class RateChoice { Auto, R40, R20 };
enum class ChannelSystem { Analog, Dji, Hdzero };
enum class DvrQuality { Low, Balanced, Best, Custom };

struct Settings {
  // channel
  int channel_mhz = 0;  // 0: none picked yet
  char band = 'R';
  bool hdzero = false;
  // dvr
  bool auto_record = false;
  bool dvr_osd = true;
  int dvr_bitrate_bps = 6000000;  // the Custom quality's (DvrFormat.kt DEFAULT_DVR_BITRATE: the settings test checks it)
  DvrQuality dvr_quality = DvrQuality::Balanced;
  int dvr_keep_gb = 0;             // 0: all of them. For the clips in dvr_keep_folder: keep_in_force() (dvr_rules.h)
  std::string dvr_folder;          // "": the system's own place for videos, in fpvDROID
  std::string dvr_keep_folder;     // the dvr_folder that dvr_keep_gb was accepted for
  // view
  bool wide = false, hdz_wide = false;  // 16:9 (else 4:3): the analog camera's, and as the HDZero VTX last said
  int fit = 0;                          // Fit
  float scale = 1;                      // kScaleMin..kScaleMax
  InfoDetail info_detail = InfoDetail::Full;
  // picture
  bool comb = true, smooth_lines = true, auto_levels = true, noise_filter = true, weak_signal = true;
  int hold_frames = 2;                  // Hide static rows: for so many frames in a row at most (0: off, to 2)
  bool vsync = false;                   // each picture shown whole; off: in strips as it is decoded, torn
  bool osd = true, hdz_hide = true;
  // signal
  RateChoice sample_rate = RateChoice::Auto;
  DiversityChoice diversity = DiversityChoice::Combine;
  bool offset_tune = true, blind_spot_repair = true;
  bool gain_auto = true;
  float gain_db = 30;                   // 0..kGainMax
  // Which, where there is more than one (AdapterChoice::key); "": any. A bus and port, "1:4"; once the adapter has been
  // seen to move to USB 3, where the system has it on another bus, both: "1:4|2:4".
  std::string adapter;
  // spectrum
  ChannelSystem spectrum_system = ChannelSystem::Analog;
  int dji_model = 0;
  std::string update_skipped;           // the newest release not to be told of again ("1.3.0")
  // the window
  bool menu_open = true;
  float menu_width = 440;               // dp
  int window_x = -1, window_y = -1, window_w = 1280, window_h = 800;  // in the desktop's units (-1: the system's choice)
  bool maximized = false, fullscreen = false;
  int tab = 0;

  static constexpr float kScaleMin = 0.2f, kScaleMax = 1.5f, kGainMax = 45;
  static constexpr float kMenuMin = 380, kMenuMax = 640;
  float aspect() const { return (hdzero ? hdz_wide : wide) ? 16.f / 9 : 4.f / 3; }
  // Analog is tuned beside its channel, by the settings alone: with an adapter plugged in, its link and what the radio has
  // fallen back to have a say too (RadioStatus::tunes_beside).
  bool tunes_beside() const { return offset_tune && sample_rate != RateChoice::R20; }
  bool operator==(const Settings &) const = default;
};

// The settings of the running app: read whole and changed a few at a time by any thread, and written to a file a moment
// after each change (whole, to a new file put in the old one's place). A file that cannot be read as settings is kept beside
// it as "<file>.damaged", and the defaults hold. One that is there and cannot be opened at the start (another program has
// it, for longer than a second) is left as it is: the defaults hold for that run, and nothing is written.
class SettingsStore {
public:
  explicit SettingsStore(std::string file);  // "": kept nowhere (tests)
  ~SettingsStore();                          // writes what is still to be written
  Settings get() const;
  void update(const std::function<void(Settings &)> &change);  // (which may ask get(), but not call update() itself)
  uint64_t revision() const;                 // moves with every change
private:
  struct Impl;
  Impl *_i;
};

// The file's text, and back: keys it does not know are left alone, values it cannot read are the defaults.
std::string to_text(const Settings &s);
Settings settings_from_text(const std::string &text);

}  // namespace kp::desk
