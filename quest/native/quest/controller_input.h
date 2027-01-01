#pragma once
#include <algorithm>
#include <cmath>

// A control is armed by an active, released sample. A held control
// returning from the system menu or a disconnect is not a new press.
struct ControllerInput {
  unsigned armed = 0;
  bool stickArmed = false;

  void cancel() {
    armed = 0;
    stickArmed = false;
  }

  int sample(unsigned active, unsigned down, bool stickActive, float x, float y) {
    int pressed = int(armed & active & down);
    armed = active & ~down;
    if (down & 16) pressed &= ~1;  // A during a stick click is never an independent confirmation.
    const float strength = std::max(std::abs(x), std::abs(y));
    // Recenter owns the stick until the click is released and the axis returns to neutral.
    if (!stickActive || (down & 16))
      stickArmed = false;
    else if (strength < .35f)
      stickArmed = true;
    else if (stickArmed && strength > .72f) {
      stickArmed = false;
      pressed |= std::abs(x) > std::abs(y) ? (x > 0 ? 32 : 64) : (y > 0 ? 128 : 256);
    }
    return pressed;
  }
};
