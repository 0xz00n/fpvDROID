// The channel of one antenna as the equalizer's gains (FrontEnd::equalize_symbol), from its scattered pilots:
// kepyur's estimate, with the comb carrier next to the adapter's DC taken from its neighbours and, in the narrow band,
// the rotations unwrapped along the channel's mean turn (fpvDROID's: docs/development.md, HDZero, "The adapter's DC").
#pragma once
#include "band.h"

namespace hdz {

// From the scattered pilots' sums over the channel window (per comb carrier: h2, the pilots squared, summed, and cnt,
// how many), in `band`, the samples' 0 Hz (the adapter's DC) at carrier dc of it (EqIn::dc). Per comb carrier: amp
// (113, the last repeated) and the rotation (ur, ui); per carrier of the band (8 per comb gap, 896): g = exp(-i rot) /
// amplitude, and with a2 (or null) the amplitude squared. (Separate arrays, not one struct of them: clang vectorises
// the a2 loop only where it can check them apart.)
void channel_gain(const float *h2r, const float *h2i, const float *cnt, float dc, Band band, float *amp, float *ur, float *ui,
                  float *g_re, float *g_im, float *a2);

}  // namespace hdz
