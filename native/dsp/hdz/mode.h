// The VTX's video modes the decoder takes (fpvDROID's addition to kepyur's decoder, which knew 720p60 alone).
//
// A mode is what its frames look like on the air: how far apart the frames start (symbols of 1056 samples at
// 27 MS/s), where in a frame the picture begins, and the picture's size. The carriers, pilots, header, cell layout
// and block coding are the same in both. The goggles name the mode from the first byte of the VTX's status packet
// (hdzero-goggle src/core/msp_displayport.c, camTypeDetect: 0xAA or 0x99 720p60, 0x44 540p90 crop); the decoder
// tells it from the frames' headers, which needs no data link (mode_of_header, ModeVote).
//
// 540p90 crop was measured on recordings of a VTX set to it (2026-12-06, Pixel 8 Pro): frames 284 symbols apart,
// every 11th 285 (90.00 Hz); after the 13-symbol header come 39 more of the same kind, so the picture starts at the
// frame's symbol 55 (720p60: 17); inside the picture one symbol in 62 is of the header's kind too and carries no
// cells (the front end takes cells only from symbols with picture points); 720 x 536 (4:3, 45 units of 16 pixels
// in 67 rows of 8).
//
// A frame's stream does not end with its own symbols (both modes; kepyur's decoder stopped at the last whole unit of
// them and left the last row's last units out). Its picture symbols carry 406 symbols' cells in 720p60 (19 to 425,
// less one of the header's kind that falls anywhere in it, two in a long frame) and end inside a unit; the rest of
// the stream comes in the next frame's symbols before its header: 720p60 symbol 2 (between the header's symbols 0-1
// and 3-18) brings that unit's last cells and the last row's last 10 units, 540p90 crop symbols 0 to 2 its last 28
// (the rest of those symbols holds no units). Measured on the app's recordings of a real VTX (2026-12-06): the units
// there parse, line up with where the frame before's picture symbols left off (not with the frame they open), and
// join that frame's picture above them. So the front end keeps a frame open until its stream is whole: at the latest
// to the next frame's symbol TAIL_END, one later after a long frame.
#pragma once
#include <algorithm>
#include <cstddef>
#include <functional>

namespace hdz {

constexpr int UNIT = 62;  // cells per unit: 16 x 8 pixels, two luma blocks (22 cells each) and their colour (9 + 9)
constexpr int TAIL_END = 2;  // the next frame's symbol that brings a frame's last cells

struct Mode {
  const char *name;
  int frame;         // symbols from one frame's start to the next ...
  int long_every;    // ... and every long_every-th frame one more
  int picture_from;  // the frame's first picture symbol (the header is its symbols 3 to 15)
  int w, h;          // the picture, pixels
  int rows, units;   // its rows of 8 lines, and units of 16 pixels in a row

  constexpr size_t stream() const { return size_t(rows) * units * UNIT; }  // cells of a frame's picture
  int cycle() const { return long_every * frame + 1; }  // symbols in long_every frames
  // The symbols from the first that carries the picture's cells to the one that brings its last, the next frame's
  // symbol TAIL_END (as the screen's latency counts them: render/latency.h).
  int picture_symbols() const { return frame + TAIL_END - picture_from; }
  // Frames a second: 27 MS/s / (N + CP) symbols a second.
  double fps() const { return 27e6 / 1056 * long_every / cycle(); }
};

inline constexpr Mode k720p60{"720p60", 426, 7, 17, 960, 720, 90, 60};
inline constexpr Mode k540p90crop{"540p90 crop", 284, 11, 55, 720, 536, 67, 45};
inline constexpr const Mode *kModes[] = {&k720p60, &k540p90crop};

// What holds a picture of any mode: the most any of them has of each measure (`of`: a member of Mode, or a function
// of it).
template <class Of>
constexpr auto largest(Of of) {
  auto most = std::invoke(of, *kModes[0]);
  for (const Mode *m : kModes) most = std::max(most, std::invoke(of, *m));
  return most;
}
constexpr int MAX_W = largest(&Mode::w), MAX_H = largest(&Mode::h), MAX_ROWS = largest(&Mode::rows);
constexpr size_t MAX_STREAM = largest(&Mode::stream);

// What a frame's header says its mode is: header_like is how many of the frame's symbols MODE_FROM to MODE_TO are of
// the header's kind. A real 720p60 VTX's header goes on for 3 symbols after the 13 (symbols 16 to 18), and its
// picture begins at 19, whatever the signal (an overloaded one too); a 540p90 crop header goes on to symbol 54.
constexpr int MODE_FROM = 19, MODE_TO = 26;
inline const Mode &mode_of_header(int header_like) { return header_like >= 5 ? k540p90crop : k720p60; }
static_assert(k540p90crop.picture_from > MODE_TO, "540p90 crop's header goes on past the symbols read");
// The longest stretch at a frame's start that holds symbols of the header's kind (540p90 crop: 3 to 54). A fade can
// cut the run short and leave 13 more after it, which look like a header of their own: a header seen within this
// many symbols of a frame's start is that frame's, not a new one.
constexpr int HEADER_SPAN = k540p90crop.picture_from;
static_assert(k720p60.picture_from <= HEADER_SPAN, "the longest header is 540p90 crop's");

// The VTX's mode, settled from what its frames' headers say, one header at a time. No single header is believed: a
// VTX changes mode on the ground, never in flight, and a 540p90 crop header reads as 720p60 when a fade cuts its run
// short (on rough recordings 1 in 14, now and then several in a row). The mode is 720p60 for a start, until
// MODE_FIRST headers in a row say it or another. After that another mode takes MODE_CHANGE more headers saying it
// than saying the settled one: about a second's frames.
constexpr int MODE_FIRST = 3, MODE_CHANGE = 60;
class ModeVote {
 public:
  const Mode &mode() const { return *mode_; }
  // A header said m. True when that made m the mode.
  bool told(const Mode &m) {
    if (&m == mode_) {
      other_ = std::max(0, other_ - 1);
      if (!settled_ && ++agree_ >= MODE_FIRST) settled_ = true;
      return false;
    }
    agree_ = 0;
    if (++other_ < (settled_ ? MODE_CHANGE : MODE_FIRST)) return false;
    mode_ = &m, settled_ = true, other_ = 0;
    return true;
  }
  // The frames stopped coming one after the other (a lock lost or found again): headers "in a row" start anew. The
  // mode and the headers against it stay: a VTX keeps its mode.
  void stream_broken() { agree_ = 0; }

 private:
  const Mode *mode_ = &k720p60;
  bool settled_ = false;       // mode_ was told by the headers, not taken for a start
  int agree_ = 0, other_ = 0;  // headers in a row that said mode_ (until settled); those that said another, less
                               // those that said mode_ (never below 0)
};

}  // namespace hdz
