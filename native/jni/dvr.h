#pragma once
#include "video.h"

namespace kp {
bool dvr_recording();
// Called after Screen::post, on the decode thread: a finished picture's buffer to the clip (DvrQueue::offer).
void offer_dvr(const Frame &f);
}
