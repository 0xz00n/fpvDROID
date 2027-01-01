// fpvDROID decoder: a white that may only be passing (Auto levels, picture_levels.h).
//
// What stands past a gap in the picture's brightnesses is an overlay (a flight controller's logo) or a bright window in
// a dark room, and the picture alone does not tell which. But a logo is gone in a few seconds, and a window stays. So
// the picture is drawn with such a white for as long as it is there, and it is the camera's only once it has been there
// for kStaysS. Gone before that, white goes back to the camera's, slowly, so the picture does not jump. So it does on a
// signal that is not clean, in which nothing says that it is there still: kept, a logo that was up as the signal turned
// weak had the picture dark for as long as it was weak.
//
// Those seconds need not be in one piece: a window that comes into view again and again adds up. They fade while there
// is no such white (kGoneS), so a logo is a new one when the flight controller starts again, and quickly while the
// signal is not clean (kUncleanS), so it is after a change of battery too. (Not at once: a good signal breaks
// too, on two recordings for some 8 ms once or twice a second, and a window would never be the camera's there.) No more
// than kStaysS are kept, and none for a white that the camera has shown already: else a minute of a window, or of
// anything bright on a camera whose white is known, would have a logo of a moment learned for good.
#pragma once
#include <algorithm>
#include <numbers>

namespace kp {

class PassingWhite {
public:
  static constexpr double kStaysS = 6;    // there for so long, it is the camera's (Betaflight's logo is up for 4 to 5)
  static constexpr double kGoneS = 30;    // so long without one, and all of that has faded ...
  static constexpr double kUncleanS = 1;  // ... or so long without a clean signal
  static constexpr double kBackS = 2;     // white is nine tenths of the way back in so long
  static constexpr float kUp = 0.5f;      // of the way white goes up at an update

  // s seconds of a picture whose brightest is white up to a gap, and past in all (the same if there is no gap), from a
  // camera that has shown `camera` so far: the brightest that is the camera's.
  float seen(float white, float past, float camera, double s) {
    const bool there = past > std::max(white, camera);
    if (there) _there_s = std::min(kStaysS, _there_s + s);
    else fade(s / kGoneS);
    go(there ? past : camera, s);
    return _there_s >= kStaysS ? past : white;
  }
  // s seconds of a signal that is not clean.
  void unclean(float camera, double s) {
    fade(s / kUncleanS);
    go(camera, s);
  }

  // The white to draw with: the camera's, or as far over it as white has gone for one that is there, or was.
  float drawn(float camera) const { return std::max(camera, _up); }

private:
  static constexpr double kBack = std::numbers::ln10 / kBackS;  // of the way back, a second

  void fade(double share) { _there_s = std::max(0., _there_s - share * kStaysS); }
  void go(float to, double s) { _up += (to > _up ? kUp : static_cast<float>(std::min(1., kBack * s))) * (to - _up); }

  double _there_s = 0;  // for how long there has been such a white, less what has faded
  float _up = 0;        // how far up white is for it
};

}  // namespace kp
