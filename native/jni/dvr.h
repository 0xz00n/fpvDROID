#pragma once
#include "video.h"

namespace kp {
bool dvr_recording();
// Called after Screen::post. The tag identifies the same field on the render and encoder threads.
void offer_dvr(const Frame &f, uint64_t preview_id);
}
