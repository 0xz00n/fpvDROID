// fpvDROID desktop: what the app shows, as its rules work it out (session.h) and the menu draws it (ui/). The Android app's
// MenuState and what is in it (android/app/src/main/java/com/fpvdroid/app: MenuView.kt, WatchInfo.kt, Spectrum.kt,
// DvrControl.kt, DevTools.kt, UsbCheck.kt), in C++. Plain values: a snapshot is handed from thread to thread whole.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kp::desk {

enum class Tone { Idle, Busy, Live, Warn, Error };

// The menu's tabs, in the rail's order.
enum class Tab { Channel, Spectrum, View, Picture, Signal, Dvr };
constexpr int kTabs = 6;

// What the decoder has locked to: an analog standard, or the HDZero modes of one raster and rate (RadioStatus.kt VideoStd).
enum class VideoStd { Ntsc, Pal, Hdz720p60, Hdz540p90, Hdz540p60, Hdz1080p30 };
struct VideoStdInfo {
  const char *title;  // "NTSC", "HDZero 720p60"
  bool hdzero;
  int width, height, fps;  // of the pictures the decoder draws of it
};
const VideoStdInfo &info(VideoStd s);
std::optional<VideoStd> video_std_named(const std::string &std);  // as the radio's status names it

// A signal a scan found: analog, or HDZero on its channel.
struct Found {
  double mhz = 0;
  std::string name;
  float snr_db = 0;
  std::string std;
  bool hdz = false;
  bool operator==(const Found &) const = default;
};

// How a figure stands: as it should, low enough to watch (amber), or bad (red).
enum class Level { Ok, Low, Bad };

// The figures of the watch for the info beside the full-screen picture (WatchInfo.kt). Empty: none to give.
struct WatchInfo {
  std::string channel;               // "R4"; "": a frequency on none
  int mhz = 0;
  std::optional<double> offset_mhz;  // how far the VTX is from mhz
  bool usb2 = false;
  std::string format;                // "NTSC"; "": no picture is locked
  std::optional<double> snr_a, snr_b;
  std::optional<int> using_antenna;  // Best: 0 A, 1 B
  std::optional<int> lock_percent;   // analog: lines that found their sync
  std::optional<double> corrupt;     // HDZero: the share of blocks received corrupt, 0..1
  std::optional<int> usb_percent;    // blocks that came over USB, of those the adapter sent
  std::optional<int> rate_msps;
  bool fell_back = false;
  bool usb_loses = false;            // at 40 MS/s, and the USB link goes on losing so much that the picture shows it (UsbLoss)
  std::optional<int> gain_db;        // where it is the app's to set
  std::optional<int> load;           // the busiest processing thread, %
  bool hdzero = false;
  bool operator==(const WatchInfo &) const = default;
};

// What the radio has seen of the bands (Spectrum.kt).
enum class SignalKind { Dji, Hdzero, HdzeroNarrow, Digital, Wifi };
struct Carrier {
  double mhz = 0, width_mhz = 0;
  float snr_db = 0;
  std::optional<SignalKind> kind;
  bool operator==(const Carrier &) const = default;
};
struct AirSignal {
  double lo_mhz = 0, hi_mhz = 0;
  SignalKind kind = SignalKind::Digital;
  std::string label;   // "DJI", "Wi-Fi 100–112"
  bool active = true;  // in use; false: on the air but idle
  bool operator==(const AirSignal &) const = default;
};
struct Spectrum {
  double first_mhz = 0, bin_mhz = 0;
  std::vector<float> db;  // over the noise floor; NaN where nothing has been seen
  std::vector<Carrier> carriers;
  double at_mhz = 0, at_width_mhz = 33;  // the stretch being swept now (0: none)
  int sweeps = 0;                        // passes done
  std::vector<AirSignal> signals;
  bool empty() const;
  bool operator==(const Spectrum &o) const;  // (what has not been seen is the same as itself, NaN or not)
};

// The Record button.
struct RecordState {
  enum class Kind { Off, Ready, Recording, Saving } kind = Kind::Off;
  VideoStd std = VideoStd::Ntsc;  // what a clip would be, or is, recorded in (not Off)
  double since = 0;               // Recording: when it was started (steady clock, s)
  bool operator==(const RecordState &) const = default;
};

// The clips in the folder.
struct ClipsInfo {
  bool known = false;
  int count = 0;
  int64_t bytes = 0;
  double seconds = 0;
  std::optional<int64_t> free;
  std::string folder{};  // which: Settings::dvr_folder as it was when they were counted
  // Those of them that are not named as the app names its clips (own_clip_name): they are never deleted, and do not
  // count towards Settings::dvr_keep_gb.
  int others_count = 0;
  int64_t others_bytes = 0;
  bool operator==(const ClipsInfo &) const = default;
};

// Developer options: IQ captures, the logs, the USB check.
struct DevState {
  enum class Capture { Idle, Waiting, Capturing, WritingOut, Saving, Saved, Failed } capture = Capture::Idle;
  double done_s = 0, total_s = 0;  // Capturing
  double written = 0;              // WritingOut: 0..1
  std::string words;               // Saved, Failed: what there is to say of it, whole (but for which one it is: nth)
  int nth = 0;                     // of a series, from 1 (0: a capture on its own)
  bool goes_on = false;            // another follows this one
  int msps = 40;                   // the rate the next capture's size is reckoned at
  bool saving_logs = false;
  std::string logs;                // what came of saving the logs ("": nothing yet)
  std::string folder;              // where it all goes, in short: "Downloads/fpvDROID"
  bool operator==(const DevState &) const = default;
  bool capturing() const { return goes_on || (capture >= Capture::Waiting && capture <= Capture::Saving); }
};
struct UsbCheckState {
  enum class Kind { Idle, Measuring, Waiting, Saving, Saved, Failed } kind = Kind::Idle;
  int msps = 0, done_s = 0;  // Measuring, Waiting
  std::string words, file;   // Saved: what it says and the report's name; Failed: why
  bool operator==(const UsbCheckState &) const = default;
};

// What stands between the adapter and the radio, where the user can put it right in the app (platform/setup.h).
enum class SetupNeeded {
  None,
  Driver,  // Windows: the adapter has a driver other than WinUSB
  Access,  // Linux: no right to open it (the udev rule is not in place), or the kernel's Wi-Fi driver holds it
};

// An adapter that is plugged in, for the picker where there is more than one.
struct AdapterChoice {
  std::string key;    // what the settings keep it by
  std::string title;  // "RTL8812BU, port 1.4"
  bool operator==(const AdapterChoice &) const = default;
};

enum class Codec { H264, H265 };
constexpr const char *name_of(Codec c) { return c == Codec::H265 ? "H.265" : "H.264"; }

// What this computer's clips are encoded with
struct ClipEncoder {
  std::string name;  // for the DVR tab: "H.265, NVIDIA"; "": there is none, no recording here
  Codec codec = Codec::H264;
  bool operator==(const ClipEncoder &) const = default;
};

// All of it, at one poll.
struct AppState {
  Tone tone = Tone::Idle;
  std::string headline;            // short: "Scanning", "R4 · 5769 MHz"
  std::string detail;              // the status line's words; with this and action both empty, the app's name instead
  std::optional<std::string> action;  // what clicking the status does ("Try again"); none: nothing
  bool locked = false;             // there is a picture
  bool radio_ready = false;        // picking a channel and scanning do something now
  bool scanning = false;
  int scan_step = 0, scan_steps = 0;
  std::vector<Found> found;
  bool scan_found_nothing = false;
  std::string stats;               // the figures at the foot of the Signal tab
  std::string usb_stop;            // ... and when the USB data last stopped for a picture or longer (UsbStops); "": never
  bool sweeping = false;           // the radio sweeps for the Spectrum tab: no picture meanwhile
  std::optional<Spectrum> spectrum;
  std::optional<VideoStd> video_std;
  RecordState record;
  ClipsInfo clips;
  std::optional<ClipEncoder> encoder;  // none: it is still being looked for
  std::optional<WatchInfo> info;   // none: no watch
  bool tunes_beside = true;        // analog, picked now on another channel, would be tuned beside that: tuned_beside()
  DevState dev;
  UsbCheckState usb_check;
  SetupNeeded setup = SetupNeeded::None;
  bool setting_up = false;
  std::vector<AdapterChoice> adapters;
  bool can_give_back = false;        // the set-up can be undone, with an adapter plugged in or without
  std::vector<std::string> notices;  // to be shown for a few seconds, each once: "Saved ...", "The oldest clip was deleted"
  uint64_t notice_seq = 0;           // the number of the last of them: a reader shows those it has not seen
  std::string update;                // a newer release's version ("1.3.0"); "": none
  bool operator==(const AppState &) const = default;
  bool quiet() const { return detail.empty() && !action; }
  // Analog on the channel at mhz is tuned beside it, clear of the adapter's blind spot, or would be. (A watch that has
  // fallen back to 20 MS/s is on its channel; the next one may be back at 40.)
  bool tuned_beside(int mhz) const { return tunes_beside && !(info && info->fell_back && info->mhz == mhz); }
  // The status has something to say over a picture with the menu away.
  bool say_over_picture() const { return !quiet() && tone != Tone::Live; }
};

}  // namespace kp::desk
