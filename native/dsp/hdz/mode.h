// The VTX's video modes the decoder takes (fpvDROID's addition to kepyur's decoder, which knew 720p60 alone).
//
// A mode is what its frames look like on the air: how far apart the frames start (symbols of 1056 samples at
// 27 MS/s), where in a frame the picture begins, the picture's size and how many cells its blocks take. The
// carriers, pilots, header, cells and block coding are the same in all. The goggles name the mode from the first
// byte of the VTX's status packet (kStatusModes); the decoder tells it from the symbols after the frames' headers,
// which needs no data link (VtxMode: ModeReader, ModeVote), and takes the VTX's word only for a mode that is none of
// its own (undecoded_mode).
//
// 540p90 crop was measured on recordings of a VTX set to it (2026-12-06, Pixel 8 Pro): frames 284 symbols apart,
// every 11th 285 (90.00 Hz); after the 13-symbol header come 39 more of the same kind, so the picture starts at the
// frame's symbol 55 (720p60: 17); inside the picture one symbol in 62 is of the header's kind too and carries no
// cells (the front end takes cells only from symbols with picture points); 720 x 536 (4:3, 45 units of 16 pixels
// in 67 rows of 8).
//
// 1080p30 likewise (rec-221735, the same day): frames 852 symbols apart, every 4th 853 (and now and then the 3rd: the
// VTX's frames keep the camera's time, 30.0005 Hz, which no fixed cycle of symbols matches); its header's kind runs to
// symbol 34 (some of 20 to 34 neither kind), so the picture starts at 35; inside it about 21 symbols of the header's
// kind, as many as the picture leaves spare, placed unevenly; 1440 x 1080 (4:3, 90 units in 135 rows) in smaller
// units: 54 cells, two brightness blocks of 19 and the colour's halves of 8 (720p60: 62, 22 and 9).
//
// A frame's stream does not end with its own symbols (every mode; kepyur's decoder stopped at the last whole unit of
// them and left the last row's last units out). Its picture symbols carry 406 symbols' cells in 720p60 (19 to 425,
// less one of the header's kind that falls anywhere in it, two in a long frame) and end inside a unit; the rest of
// the stream comes in the next frame's symbols before its header: 720p60 symbol 2 (between the header's symbols 0-1
// and 3-18) brings that unit's last cells and the last row's last 10 units, 540p90 crop symbols 0 to 2 its last 28
// (the rest of those symbols holds no units). Measured on the app's recordings of a real VTX (2026-12-06): the units
// there parse, line up with where the frame before's picture symbols left off (not with the frame they open), and
// join that frame's picture above them. 1080p30 is laid out as 720p60 is: its picture symbols (796 of them) bring
// 655,304 to 655,311 of the stream's 656,100 cells, and the next frame's symbol 2 the rest, the last row's last 14
// units. So the front end keeps a frame open until its stream is whole: at the latest to the next frame's symbol
// TAIL_END, one later after a long frame.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <string_view>
#include <utility>

#include "datalink.h"

namespace hdz {

constexpr int TAIL_END = 2;  // the next frame's symbol that brings a frame's last cells

struct Mode {
  const char *name;
  int frame;         // symbols from one frame's start to the next ...
  int long_every;    // ... and every long_every-th frame one more
  int picture_from;  // the frame's first picture symbol (the header is its symbols 3 to 15)
  int w, h;          // the picture, pixels
  int rows, units;   // its rows of 8 lines, and units of 16 pixels in a row
  int luma, chroma;  // a unit's cells: two luma blocks of `luma` (8 x 8 pixels each), then its colour's two halves
                     // (Cb, Cr) of `chroma`

  constexpr int unit() const { return 2 * (luma + chroma); }                 // cells
  constexpr size_t row_cells() const { return size_t(units) * unit(); }    // cells of a picture row
  constexpr size_t stream() const { return size_t(rows) * row_cells(); }  // cells of a frame's picture
  constexpr int cycle() const { return long_every * frame + 1; }              // symbols in long_every frames
  // The symbols from the first that carries the picture's cells to the one that brings its last, the next frame's
  // symbol TAIL_END (as the screen's latency counts them: render/latency.h).
  constexpr int picture_symbols() const { return frame + TAIL_END - picture_from; }
  // Frames a second: 27 MS/s / (N + CP) symbols a second.
  constexpr double fps() const { return 27e6 / 1056 * long_every / cycle(); }
};

inline constexpr Mode k720p60{"720p60", 426, 7, 17, 960, 720, 90, 60, 22, 9};
inline constexpr Mode k540p90crop{"540p90 crop", 284, 11, 55, 720, 536, 67, 45, 22, 9};
inline constexpr Mode k1080p30{"1080p30", 852, 4, 35, 1440, 1080, 135, 90, 19, 8};
inline constexpr const Mode *kModes[] = {&k720p60, &k540p90crop, &k1080p30};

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

// A frame's mode from the symbols after its header, read one at a time (the frame's symbol s from 0: a picture symbol,
// or one of the header's kind, as symbol_kind.h tells them). A real 720p60 VTX's header goes on for 3 symbols after
// the 13 (symbols 16 to 18) and its picture begins at 19, whatever the signal (an overloaded one too); 1080p30's goes
// on to 34 and 540p90 crop's to 54. So: fewer than 5 of symbols 19 to 26 of the header's kind is 720p60, told at 26;
// else 4 or more picture symbols in 43 to 50 is 1080p30 (of the frames recorded: 7 or 8 every time) and fewer 540p90
// crop (0 nearly every time), told at 50.
class ModeReader {
 public:
  static constexpr int SHORT_FROM = 19, SHORT_TO = 26, LONG_FROM = 43, LONG_TO = 50;
  // The frame's mode once symbol s tells it (once a frame), else null.
  const Mode *symbol(int s, bool picture) {
    if (s >= SHORT_FROM && s <= SHORT_TO) header_like_ += !picture;
    if (s == SHORT_TO && header_like_ < 5) return &k720p60;
    if (s >= LONG_FROM && s <= LONG_TO) picture_ += picture;
    if (s == LONG_TO && header_like_ >= 5) return picture_ >= 4 ? &k1080p30 : &k540p90crop;
    return nullptr;
  }

 private:
  int header_like_ = 0, picture_ = 0;
};
static_assert(k540p90crop.picture_from > ModeReader::LONG_TO, "540p90 crop's header goes on past the symbols read");
static_assert(k1080p30.picture_from < ModeReader::LONG_FROM, "1080p30's picture has begun by the symbols read");
// The longest stretch at a frame's start that holds symbols of the header's kind (540p90 crop: 3 to 54). A fade can
// cut the run short and leave 13 more after it, which look like a header of their own: a header seen within this
// many symbols of a frame's start is that frame's, not a new one.
constexpr int HEADER_SPAN = k540p90crop.picture_from;
static_assert(k720p60.picture_from <= HEADER_SPAN && k1080p30.picture_from <= HEADER_SPAN,
              "the longest header is 540p90 crop's");

// The VTX's mode, settled from what its frames say, one frame at a time. No single frame is believed: a VTX changes
// mode on the ground, never in flight, and a 540p90 crop header reads as 720p60 when a fade cuts its run short (on
// rough recordings 1 in 14, now and then several in a row). The mode is 720p60 for a start, until MODE_FIRST frames
// in a row say it or another. After that another mode takes MODE_CHANGE more frames saying it than saying the settled
// one: about a second's frames (two at 1080p30). Each other mode is counted apart.
constexpr int MODE_FIRST = 3, MODE_CHANGE = 60;
class ModeVote {
 public:
  const Mode &mode() const { return *mode_; }
  // A frame said m. True when that made m the mode.
  bool told(const Mode &m) {
    if (&m == mode_) {
      for (int &o : other_) o = std::max(0, o - 1);
      if (!settled_ && ++agree_ >= MODE_FIRST) settled_ = true;
      return false;
    }
    agree_ = 0;
    int &o = other_[std::find(std::begin(kModes), std::end(kModes), &m) - kModes];
    if (++o < (settled_ ? MODE_CHANGE : MODE_FIRST)) return false;
    mode_ = &m, settled_ = true;
    for (int &x : other_) x = 0;
    return true;
  }
  // The frames stopped coming one after the other (a lock lost or found again): frames "in a row" start anew. The
  // mode and the frames against it stay: a VTX keeps its mode.
  void stream_broken() { agree_ = 0; }

 private:
  const Mode *mode_ = &k720p60;
  bool settled_ = false;  // mode_ was told by the frames, not taken for a start
  int agree_ = 0;         // frames in a row that said mode_ (until settled)
  // per mode (kModes' order), the frames that said it less those that said mode_ (never below 0)
  int other_[std::size(kModes)] = {};
};

// The VTX's mode as the front end follows it, frame by frame. A frame whose header was seen is read (ModeReader), and
// what it said is a vote on the mode (ModeVote) only once the next header shows that it ended where a frame of that
// mode ends. A frame begun at a false header (a fade cuts 540p90 crop's long run of the header's kind, and 13 more of
// it look like a header) reads its mode from the wrong symbols, as 1080p30 when the false header is late in the run,
// and the next header comes too soon: on the weakest 540p90 crop recording four such frames at the lock had settled
// the mode on 1080p30.
class VtxMode {
 public:
  const Mode &mode() const { return vote_.mode(); }
  // A frame begins, `gap` symbols after the one before (0: it is the first since the stream broke): at a header seen
  // or, its header not seen, on schedule. True when that made what the frame before said the mode.
  bool frame_begins(bool header_seen, uint64_t gap) {
    const Mode *said = std::exchange(said_, nullptr);
    reader_ = {};
    if (!header_seen || !said) return false;
    const uint64_t frame = uint64_t(said->frame);
    return (gap == frame || gap == frame + 1) && vote_.told(*said);
  }
  // That frame's symbol s (from 0), if its header was seen: a picture symbol, or one of the header's kind. False when
  // with it the frame says another mode than mode(): its header was misread, or the VTX's new mode is not settled
  // yet. Either way it is no picture of this mode.
  bool symbol(int s, bool picture) {
    const Mode *said = reader_.symbol(s, picture);
    if (!said) return true;
    said_ = said, agreed_ = said == &mode();
    return agreed_;
  }
  // The frame under way has said its mode (by its symbol 26 or 50). One begun without its header is not read, and
  // never does.
  bool frame_said() const { return said_ != nullptr; }
  // The last frame read said mode(). Only then may frames be started on schedule, their header not seen: a 1080p30
  // frame is three of 540p90 crop's and two of 720p60's, so its headers fit their schedules too, and frames started
  // on those would be its picture's middle.
  bool agreed() const { return agreed_; }
  // The frames stopped coming one after the other (a lock lost or found again): what the last one said waits for no
  // header any more. The mode and the frames against it stay: a VTX keeps its mode.
  void stream_broken() { vote_.stream_broken(), said_ = nullptr, agreed_ = false; }

 private:
  ModeVote vote_;
  ModeReader reader_;           // of the frame under way
  const Mode *said_ = nullptr;  // what that frame said, once it has: a vote when the next one begins
  bool agreed_ = false;
};

// The VTX's own word on its mode: the first byte of its status packet (the data link: Osd::status), as the goggles
// read it (hdzero-goggle src/core/msp_displayport.c, camTypeDetect; the names after its video_resolution_t). A mode
// the decoder takes is one of kModes by the same name. The others are named so that a watch can say which mode it
// cannot show: their frames are not those of kModes, but the symbols after the headers alone do not tell (before the
// decoder took 1080p30, its frames read as 540p90 crop), and the picture they decode to is noise.
struct StatusMode {
  uint8_t code;
  const char *name;
};
inline constexpr StatusMode kStatusModes[] = {  // (camTypeDetect's order)
    {0xAA, "720p60"},
    {0x99, "720p60"},  // (what a VTX with a 4:3 camera sent in 720p60, 2026-12-06)
    {0x66, "720p50"},
    {0xCC, "720p30"},
    {0xEE, "540p90"},      // 16:9
    {0x55, "960x720p60"},  // (not seen on the air here)
    {0x44, "540p90 crop"},
    {0x33, "540p60"},
    {0x77, "1080p30"},
    {0xBB, "1080p24"},
};
// Whether the decoder takes the mode the goggles call `name`: a mode added to kModes is taken from then on, with
// nothing to change here ...
constexpr bool decoder_takes(std::string_view name) {
  return std::any_of(std::begin(kModes), std::end(kModes), [name](const Mode *m) { return name == m->name; });
}
// ... as long as it goes by the goggles' name (under another it would count as not decoded, and have its frames kept
// back)
static_assert(std::all_of(std::begin(kModes), std::end(kModes), [](const Mode *m) {
  const auto named = [m](const StatusMode &s) { return std::string_view(s.name) == m->name; };
  return std::any_of(std::begin(kStatusModes), std::end(kStatusModes), named);
}), "every mode the decoder takes goes by the name the goggles give it");
// The mode a status packet's first byte names; nullptr: a byte the goggles do not know.
inline const StatusMode *status_mode(uint8_t code) {
  for (const StatusMode &m : kStatusModes)
    if (m.code == code) return &m;
  return nullptr;
}
// The mode the VTX says it is in, when that is one the decoder does not take: then the front end gives none of its
// frames, whatever they read as, and a watch names the mode instead. nullptr otherwise (no status packet yet, a mode
// the decoder takes, a byte the goggles do not know): the frames decide alone, as they do before the data link has a
// packet. The status byte only ever keeps frames back; it never picks between the decoder's modes.
inline const StatusMode *undecoded_mode(const Osd &link) {
  if (!link.have_status) return nullptr;
  const StatusMode *m = status_mode(link.status[0]);
  return m && !decoder_takes(m->name) ? m : nullptr;
}

}  // namespace hdz
