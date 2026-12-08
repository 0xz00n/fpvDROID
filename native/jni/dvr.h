#pragma once
#include "video.h"

namespace kp {
// Called after Screen::post, on the analog decode thread. The DVR never retains the decoder's Frame.
void offer_dvr(const Frame &f);
}
