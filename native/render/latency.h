// fpvDROID screen: how old the picture is when it is shown, from the adapter taking its lines (LineTimes, video.h)
// to the screen: to the present that has them being handed to the compositor (eglSwapBuffers), and, where the
// display says when each present went up (EGL_ANDROID_get_frame_timestamps), to that.
//
// Measured at the two ends of the picture: its top line (row 0, the oldest line of a whole field) and its bottom
// line. With whole fields the top line waits a field for the rest of the picture; with strips (PictureOpts::strips)
// it goes up with the first strip. Those are medians, which say nothing of the strips that come late now and then: a
// Pixel 8 Pro's read 6 to 8 ms with a third of the strips 15 ms late. So each part the picture comes in is measured as
// well, by its oldest line: what one in twenty takes longer than, and for the log one in a hundred and the worst.
#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace kp {

// A delay (ms) at the two ends of the picture, its top line and its bottom line: medians; and what the slowest
// twentieth of its parts took longer than (strips; without them, whole pictures).
struct Delay {
  float top = 0, bottom = 0, slow = 0;
};

// Over one window (LatencyMeter::take): ms; 0 where there were none.
struct LatencyStats {
  float seconds = 0;             // the window
  int presents = 0, shown = 0;   // presents, and of them those the display said it showed
  int dropped = 0, unknown = 0;  // ... replaced before they were shown; the display could not say
  Delay handed;                  // a picture's top / bottom line taken -> the present with it handed over
  Delay displayed;               // ... -> on the display (the present, or the first after it shown)
  // ... -> on the display as the compositor expects it (its next composition after the present, plus its own delay
  // from composition to the display): there for every present, where the display's own times are not (too many
  // presents a second for its history of them, with strips)
  Delay expected;
  // where the time goes (medians): the newest line in a part taken -> it handed to the screen (radio and decoder); the
  // first handed to the screen since the last present -> the next present handed over (the render thread)
  float to_screen = 0, render = 0;
  float swap = 0;                // ... of which in the call that hands a present over (eglSwapBuffers)
  // the display as the window ended (LatencyMeter::take is told)
  float refresh_hz = 0;          // its refresh rate (0: not known)
  bool front = false;            // front-buffer drawing: "handed over" is drawn into the buffer the display shows,
                                 // and "expected" is that plus half a refresh (the display gives no times)
};

// Every part of the picture since the last take_tail(), its oldest line taken -> handed over: ms.
struct LatencyTail {
  int parts = 0;
  float median = 0, p95 = 0, p99 = 0, worst = 0;
};

// The window as JSON for the app (RadioStatus.kt reads it: PictureDelay), and with the parts of the windows since the
// last such line as a line for the log.
std::string latency_json(const LatencyStats &s);
std::string latency_log(const LatencyStats &s, const LatencyTail &tail);

// The lines of the picture that are new to the screen, by when the adapter took them (steady clock, s; 0: not known).
struct NewLines {
  // A part of the picture as the screen was given it (a strip, or all of it).
  struct Part {
    double first_t = 0;      // its first line, the oldest
    float to_screen_ms = 0;  // its last line taken -> given to the screen
  };
  double top_t = 0, bottom_t = 0;  // the picture's top / bottom line (0: not among them)
  std::vector<Part> parts{};

  // Lines that came after these: of two tops, or two bottoms, theirs counts.
  void add(const NewLines &later);
};

class LatencyMeter {
public:
  // What a query of a present's display time (poll) gives besides a time.
  static constexpr int64_t kPending = -2;  // not on the display yet
  static constexpr int64_t kDropped = -1;  // never will be: a later present took its place first
  static constexpr int64_t kUnknown = -3;  // the display no longer says (or never did)
  static constexpr double kGiveUpS = 0.5;  // a present still pending this long after it was handed over is given up

  // A present handed to the compositor. Times on the steady clock, s.
  struct Present {
    double t = 0;         // when it was handed over
    uint64_t id = 0;      // its number for poll() (0: none)
    double expected = 0;  // when the compositor expects to show it (0: not known)
    double posted = 0;    // when the first of what it shows was handed to the screen (0: not known)
    float swap_ms = 0;    // how long the call that handed it over took (0: not known); front buffer: until drawn
  };
  // ... and the lines that are in it for the first time.
  void presented(const Present &p, const NewLines &lines);
  // When the presents still waiting went up: query(id) gives the time (ns, steady clock) or one of the codes above.
  // In order, as far as the first one still pending. A dropped present's lines went up with the first one after it
  // that was shown.
  void poll(double now, const std::function<int64_t(uint64_t)> &query);
  // The window since the last take() (or the first present), and a new one from now. refresh_hz, front: the display
  // as it is now (LatencyStats).
  LatencyStats take(double now, float refresh_hz = 0, bool front = false);
  // ... and every part of the windows taken since the last call.
  LatencyTail take_tail();
  // Forget the presents waiting for a display time (a new window surface).
  void forget();

private:
  struct Waiting {
    uint64_t id;
    double t;
    NewLines lines;
  };
  // the samples of a window: at the two ends of the picture, and of each of its parts
  struct Samples {
    std::vector<float> top, bottom, parts;
    void add(const NewLines &lines, double to);  // from when each was taken, where that is known, to `to`
    Delay take();  // ... and the samples gone
  };

  std::deque<Waiting> _wait;
  NewLines _carry;  // of dropped presents, still to go up
  Samples _handed, _displayed, _expected;
  std::vector<float> _to_screen, _render, _swap;
  std::vector<float> _tail;  // take_tail's
  int _presents = 0, _shown = 0, _dropped = 0, _unknown = 0;
  double _t0 = 0;
};

}  // namespace kp
