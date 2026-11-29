// fpvDROID decoder: one line of video out of the sample rings into a row of pixels: what the notch chain
// (picture_filters.h) made of a PAL line, or of an NTSC line with the comb filter off. (With it on an NTSC line
// is drawn by the whole-line separator, line_separator.h.)
#pragma once
#include <complex>
#include <cstdint>
#include <optional>
#include <vector>

#include "burst_lock.h"
#include "rings.h"
#include "sync_levels.h"
#include "video_std.h"

namespace kp {

// A line of video between the decoder's sync tracking and the picture: where it is and what was measured on it.
struct LineInfo {
  double ls = -1;      // its start (the hsync's leading edge), in samples
  int64_t k = -1;      // its row in the field's picture; outside 0 .. PictureWindow::lines - 1 it is not picture
  int field = -1;
  bool col = false;    // drawn in colour
  bool pal_v = false;  // PAL: this line's V is switched
  double phase = 0;    // the burst's reference phase and amplitude after this line's burst
  float mag = 0;
  // A noisy signal's colour (BurstLock::calm): how calm it is drawn, U and V smoothed down the field and along the
  // line
  Calm calm;
  // Its sync was at other levels than the decoder's (the signal has jumped: SyncLevels::look): it is drawn
  // against these, its own
  std::optional<LevelPair> own;
};

// What a line is drawn with besides itself: the decoder's levels and timing as of now.
struct DrawParams {
  float sign, tip, blank;  // polarity; sync tip and blanking levels, MHz
  double cdel;             // chroma filter delay minus luma filter delay, samples
};

class LineDrawer {
public:
  LineDrawer(int width, double fs);
  // Forgets the line before (PAL-D).
  void set_std(const VideoStd &s);
  // The line into row (`width` RGBX pixels): luma between the two samples either side of each pixel, chroma
  // likewise, turned onto the burst's phase and scaled, PAL-D averaged with the line before, to RGB. Pixels
  // whose samples are not in the rings (past the stream's end, or too far back) are black.
  void draw(uint32_t *row, const SampleRings &R, const LineInfo &l, const DrawParams &p);

private:
  // pixels [x0, x1) of the row, from the samples at base (the picture's start) on
  void draw_grey(uint32_t *row, const SampleRings &R, double base, float yscale, int x0, int x1, const DrawParams &p);
  void draw_colour(uint32_t *row, const SampleRings &R, double base, float yscale, std::complex<float> rot, float k_uv,
                   bool pal_v, int x0, int x1, const DrawParams &p);
  void draw_colour_calm(uint32_t *row, const SampleRings &R, double base, float yscale, std::complex<float> rot,
                        float k_uv, Calm calm, int x0, int x1, const DrawParams &p);

  static constexpr int kPad = 3;  // entries past the row's end in what the draw loops read per pixel (set_std)
  // draw_colour_calm: U and V at every so many pixels (a cell), each the mean over Calm::cells cells either side
  static constexpr int kCalmStep = 4;
  int _w;
  double _fs;
  double _a0 = 0, _aw = 0;  // the picture's start after the line's, and its width, in samples
  bool _pal = false;
  std::vector<double> _px_off;  // pixel x is _px_off[x] samples into the line's picture
  std::vector<float> _prev_u, _prev_v;  // PAL-D: the previous line's U/V
  // draw_colour_calm: the line's U and V summed up to each cell; what the lines above it in the field had at each
  // cell (smoothed); and the last line drawn that way, its row and field
  std::vector<float> _sum_u, _sum_v, _calm_u, _calm_v;
  int64_t _calm_k = -2;
  int _calm_field = -1;
};

}  // namespace kp
