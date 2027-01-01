// fpvDROID decoder: the picture's black and white points, from the picture itself (PictureOpts::auto_levels, the
// app's Auto levels).
//
// The sync gives the decoder blanking and the sync depth, and a standard signal has black at blanking and white
// 2.5 sync depths above it (PAL: 2.33; VideoStd::white). An FPV camera seldom keeps to that: some put their black
// above blanking (a washed-out, grey picture), some their white well under the standard's (a dull one) or over it
// (whites cut off flat), and the transmitter's video input moves both. So the camera's range is learned from the
// picture: the darkest and the brightest it has sent, drawn black and white.
//
// Only the brightness: the colour is drawn as the signal has it, not stretched with it. Stretched as well (1.7
// times, on a flight's dull picture), its saturated green and the colour noise in the trees went out of range:
// 13 to 17 % of the pixels had a channel at 255 and 11 to 14 % one at 0, against 4 to 6 % and 3 to 4 % with the
// colour as it is (and 1 % and 2 to 4 % with neither stretched).
//
// How it is measured: every other picture line, of those that are seen (PictureWindow::lit: many cameras have blanking
// on the others, and with the OSD's outlines those few were enough to be the picture's darkest, 0.08 of white on
// recordings whose own is 0.14), kPoints points across the middle of the line (the window's edges may hold a porch),
// each the mean of one subcarrier period of the ring's samples (that takes the colour out where the ring holds the
// discriminator's output as it is, with the comb filter, and some of the noise in any case), into a histogram
// (level_histogram.h). Every kUpdateLines measured lines (about a field), its 1st percentile is the darkest of the
// picture, and the brightest is as below, as far as two updates in a row agree on them (a field's flash or click does
// not count). Only lines whose hsync was found, and only from a clean signal (the decoder's word: the hold not carrying
// the lines, and the sync's snr kLearnSnr or more): the range only widens, and noise would widen it for good (on a
// flight whose sync snr hovered about 30, its white crept from 0.79 to 0.86 in ten seconds). A line that is not clean
// lets go of what was counted.
//
// The brightest is the camera's, not the OSD's: the flight controller lays its text and its logo over the picture in a
// white of its own, over what the camera reaches (1.2 on a flight whose dusk ended at 0.45). Its text alone is close
// to 1 % of the picture, and the Betaflight logo, up for the first seconds, is more: as the range only widens, it kept
// that whole flight dark. Two things tell an overlay from the camera's picture:
// - Its strokes are thin, and a sky or a window is not. So a brightness counts for white only where it holds over kHeld
//   points in a row (1.8 us, a 29th of the picture's width): the lowest of each kHeld neighbours that are no more than
//   kHeldBins apart goes into a histogram of its own, and the brightest is that one's 99th percentile. That leaves out
//   the text, and most of the logo. (The lowest of any kHeld neighbours is half way up at an edge, and the edges of a
//   bold logo filled the gap under it, the next rule's: made up in 48 places and sizes, 10 were learned at 0.83 to 0.92
//   where the camera's white was 0.78. But a tenth of white is too close for a camera's picture: a blown-out sky was
//   0.89 by that, and is 1.11.)
// - A camera's picture has something of every brightness up to its brightest, and an overlay has nothing under it: what
//   is left of a logo stands past a gap (kGapBins with next to nothing in them). So does a bright window in a dark
//   room. Such a white is drawn with, but is the camera's only if it stays (passing_white.h). (With every new white
//   made to stay first, gap or not, a sky that came and went took the picture's brightness up and down with it: 17 s
//   of a flight's minute were drawn with a passing white, against 0.4 s.)
// The darkest is the plain percentile. The OSD's black outlines do pull it down (to 0.14 for 0.26 on a recording), but
// a camera's shadows are thin too, in grass and twigs: counted only where they hold over kHeld points, twice as much of
// the picture or more went black (3 to 5 % of it became 8 to 11 %).
//
// How the range is learned: the first two updates set it; after that it only widens, never narrows. Black goes down
// and white up half the way at each update that shows the picture darker or brighter than the range so far (a sky,
// a shadow coming in), so most of the way within a tenth of a second; a dull scene after a bright one leaves it as
// it was, for the camera's range has not changed. Within limits: black no lower than kBlackLo or higher than
// kBlackHi, white no lower than kWhiteLo or higher than kWhiteHi, and black to white never less than kMinSpan (a
// first look at the night, or at a grey wall, is stretched 1/kMinSpan at the most). It starts over with the
// decoder: on a new channel, and on a change of the sample rate. It is eased in over kInS as it is first learned,
// and as it is switched on again (switched off, the standard's levels at once, and nothing is learned meanwhile).
//
// On a weak signal the range stays in use (the picture keeps its look through a fade; on the recordings its noise
// was no worse to see than with the standard's levels), but nothing is learned: the noise reached past both ends of
// a fading flight's picture (0.04..0.91 at a sync snr of 44, -0.10..1.17 in the noise), and the range would keep it.
#pragma once
#include <optional>

#include "level_histogram.h"
#include "passing_white.h"
#include "rings.h"
#include "sync_levels.h"
#include "video.h"
#include "video_std.h"

namespace kp {

class PictureLevels {
public:
  static constexpr int kUpdateLines = 128;  // measured lines to an update
  static constexpr float kBlackLo = -0.1f, kBlackHi = 0.3f, kWhiteLo = 0.6f, kWhiteHi = 1.5f, kMinSpan = 0.6f;
  static constexpr float kLearnSnr = 36;  // the sync's snr a clean signal has (the decoder's to judge: line())
  static constexpr double kInS = 0.5;     // how long the range takes to be eased in

  // Off until set_on(true): the standard's levels (drawn() is BlackWhite{}).
  explicit PictureLevels(double fs);
  // On: the learned range drawn, eased in, and learned on. Off: the standard's levels from now on; what was learned is
  // kept for when it is on again. Cheap to call for every line.
  void set_on(bool on);
  // The standard: where in a line to measure, over how many samples a point is, and how many lines a second there are.
  void set_std(const VideoStd &s);
  // The picture line of row k has ended (told of each: the lines are the clock here): it began at ls, its brightness is
  // on this scale. locked: its hsync was found; clean: the signal is clean enough to learn from (the hold not carrying
  // the lines, and the sync's snr kLearnSnr or more). Learns from it only when both; a line that is not clean lets go of
  // what was counted.
  void line(int64_t k, const SampleRings &R, double ls, const BrightnessScale &scale, bool locked, bool clean);

  // What the picture is drawn with: the learned range, eased in as it is first learned, and white as far up as what
  // stands past a gap, while it is there.
  BlackWhite drawn() const { return {_use * _camera.black, 1 + _use * (_passing.drawn(_camera.white) - 1)}; }
  // The camera's range as learned so far (BlackWhite{} until there is one).
  BlackWhite camera() const { return _camera; }

private:
  static constexpr int kPoints = 64;                            // measured across a line ...
  static constexpr double kFrom = 0.04, kTo = 0.96;             // ... over this part of the picture window
  static constexpr float kDarkest = 0.01f, kBrightest = 0.99f;  // the percentiles taken as the picture's range
  static constexpr int kHeld = 3;             // points in a row a brightness holds over, to count for white ...
  static constexpr int kHeldBins = 35;        // ... in so many bins (a third of black to white)
  static constexpr int kGapBins = 10;         // a gap: so many bins (a tenth of black to white) ...
  static constexpr float kGapShare = 0.001f;  // ... with no more than this of the picture in them
  static constexpr float kWiden = 0.5f;       // of the way the range widens at an update

  // What an update shows: the darkest, the brightest up to a gap, and the brightest of all (the same without a gap).
  struct Seen {
    float black, white, past;
  };
  Seen seen() const;
  float whitest() const { return _learned ? _camera.white : 0; }  // the camera's so far (0: none is known)
  void update();
  void restart_count();

  double _fs;
  bool _on = false;
  PictureWindow _window = kNtsc.window;
  double _from = 0, _step = 0;  // the first point's offset from the line's start, and from one point to the next
  int _box = 1;                 // samples to a point: a subcarrier period's whole samples ...
  float _part = 0;              // ... and the share of the one after
  float _in = 0;                // how far _use moves a line
  double _line_s = 0;           // from one line that is seen to the next (on the average: none are in the vertical sync)
  LevelHistogram _points;       // every point ...
  LevelHistogram _held;         // ... and what each kHeld in a row hold (kLo: nothing)
  int _lines = 0;               // measured lines in them
  bool _odd = false;            // every other line
  std::optional<Seen> _last;    // the last update's
  bool _learned = false;
  BlackWhite _camera;           // the camera's range
  PassingWhite _passing;        // what stands past a gap
  float _use = 0;               // how much of the range is used, 0..1
};

}  // namespace kp
