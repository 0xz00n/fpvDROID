// fpvDROID desktop: what the radio says of itself at one poll, as far as the app's rules go by it, and how old the picture
// is: Radio::Status and LatencyStats in the app's terms (shell/from_radio.h). The Android app's RadioStatus.kt. Every number
// in it is finite.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "settings.h"
#include "state.h"

namespace kp::desk {

struct RadioStatus {
  enum class Mode { Idle, Scan, Watch, Test, Sweep };
  // What ended the receiver: the chip's USB data path wedged, a USB 2 link too slow for video, or anything else.
  enum class Stopped { Wedged, Usb2TooSlow, Other };

  // The decoder's view of the picture.
  struct Video {
    bool locked = false;
    // Analog: the share of the last two fields' lines that found their own sync, 0..1; HDZero: 1 with a picture.
    double lock = 0;
    std::string std;  // "NTSC", "HDZero 720p60"
    std::optional<VideoStd> video_std;  // that, where it is one the app knows the pictures of
    double rate = 0;  // the standard's fields or the mode's frames a second: 59.94, 59.9991 (0: none)
    bool colour = false;
    double fps = 0;
    // To be shown at 16:9 (else 4:3), where the radio knows: as an HDZero VTX says. Analog: none.
    std::optional<bool> wide;
  };
  // The two antennas, each alone and in the stream out (dB).
  struct Antennas {
    DiversityChoice diversity = DiversityChoice::Combine;
    int active = 0;  // on Best, the one in use: 0 A, 1 B
    double snr_a = 0, snr_b = 0, snr_c = 0;
  };
  // An HDZero watch's picture blocks since it began, with hiding on: all decoded, and those received corrupt.
  struct Blocks {
    int64_t all = 0, bad = 0;
  };
  // A stream test: how far it has got, or with `done` its result.
  struct Test {
    bool done = false, tuned = false;  // tuned: the radio is at the test's rate, having let go of what it did before
    double rate_msps = 0, seconds = 0;
    int64_t banks = 0, expected = 0;
    int64_t lost = 0, reset_lost = 0;  // blocks lost, or come without their samples; those that resets of the port cost
    double auto_leaves_s = -1;  // when a watch on Auto would have left 40 MS/s for 20 (-1: not, or this is not 40)
    int64_t seq_gaps = 0, restarts = 0;
    int bad_seconds = 0;     // how many of its seconds something was lost in
    int64_t picture_s = 0;   // for so many seconds there was a picture
    int64_t longest_ms = 0;  // the longest it waited for a block
    int64_t stale = 0, holed = 0, unwedged = 0, port_resets = 0;  // of the receiver's counts (wsdr::RxStatus)
    int64_t app_dropped = 0;  // blocks that came, but that one of the app's threads was too slow for
    int usb_core = -1;        // the core that serves the USB's interrupts (-1: not found)
    std::string json;         // all of it, for the log and the report
  };
  // A signal a scan has seen, and how many whole seconds ago it last saw it.
  struct Pilot {
    Found found;
    int64_t age_s = 0;
  };

  Mode mode = Mode::Idle;

  // the adapter and its stream
  bool open = false, usb3 = false;
  // Why the receiver has ended: nothing more comes until the adapter is opened again. None: it has not.
  std::optional<Stopped> stopped;
  double usb2_mb_s = 0;  // what the USB 2 link carries, MB/s, as measured at the open (0: USB 3, or not measured)
  std::string rx_state, rx_error, last_fault;
  const std::string &fault() const { return rx_error.empty() ? last_fault : rx_error; }  // what went wrong last
  int64_t banks = 0;    // blocks of samples received since the open
  int64_t restarts = 0;
  // blocks lost on the way: ones the adapter's stream gave up on, ones dropped in the queue behind the USB link, and
  // ones dropped before the decoder
  int64_t stream_dropped = 0, queue_dropped = 0, decode_dropped = 0;
  // Of stream_dropped, those the watch now running lost in its last few seconds while a processing thread was busy: the
  // radio's measure of the computer not keeping up.
  int64_t late_busy = 0;
  double load = 0;             // the busiest of the processing threads, 0..1 of its time
  bool demod_busiest = false;  // ... and that is the one that demodulates, which Weak signal recovery alone keeps busy

  // the watch
  double watch_hz = 0, watch_msps = 0;
  bool hdzero = false;    // what the watch decodes (or would, idle); else analog
  bool fallback = false;  // 40 MS/s kept dropping out: watching at 20
  // ... and this watch is one that does: HDZero stays at 40, and USB 2 is slower still, whatever `fallback` says
  bool fell_back() const { return fallback && watch_msps == 20; }
  // An analog watch begun now on another channel would be tuned beside that, clear of the adapter's blind spot.
  bool tunes_beside = false;
  bool gain_auto = false;
  double gain_db = 0;                 // the adapter's now
  std::optional<double> snr_db;       // none: not measured
  std::optional<double> carrier_mhz;  // where the VTX watched is, as measured; none: it is not
  Video video;
  std::string undecoded_mode;         // the mode an HDZero VTX says it is in, where that is not decoded ("1080p24")
  std::optional<Blocks> hdz_blocks;   // none: not an HDZero watch
  std::optional<Antennas> antennas;   // none: one path, or before a watch's first block

  // the scan
  int scan_step = 0, scan_steps = 0;
  std::vector<Pilot> pilots;  // what the one under way, or the last one, has seen

  std::optional<Test> test;
};

// How old the picture is on screen, over the last second or so: from the adapter taking a line to that line on the
// screen, as far along that way as the display lets it be measured. Each is none where there is no such measurement.
struct PictureDelay {
  struct Ends {
    double top_ms = 0, bottom_ms = 0;  // the picture's top line and its bottom line
    double slow_ms = 0;                // one in twenty of its parts took longer (0: not known)
  };
  std::optional<Ends> shown;     // to the display showing it, as the display itself says
  std::optional<Ends> expected;  // ... as it is expected to; with `front`, to it being drawn, plus half a refresh
  std::optional<Ends> queued;    // to the frame being handed to the display
  double refresh_hz = 0;         // the display's (0: not known)
  bool front = false;            // drawn straight into what the display shows
};

}  // namespace kp::desk
