#pragma once
#include "video.h"

namespace kp {
// Called after Screen::post, on the analog decode thread. A completed RGBX allocation can be exchanged for a spare.
void offer_dvr(const Frame &f);
}
