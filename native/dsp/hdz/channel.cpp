#include "channel.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hdz {

namespace {

// The comb carrier with a neighbour each side (1..110) within 1.5 carriers of the adapter's DC at carrier dc, or -1.
// The 8812BU's DC canceller leaves a notch at the samples' 0 Hz, its signal 3 dB down at about +-50 kHz (MEASURED on
// the owner's recordings of 2026-12-05): a comb carrier one carrier from it (16.6 kHz in the narrow band, 26.4 in the
// wide) is turned by up to 70 degrees, two carriers off it is not harmed (the synthetic notch of 40 kHz, the DC at
// every carrier from 101 to 133 and -131 to -99 in the narrow band and 61 to 101 in the wide, each antenna setting:
// with a comb carrier one off the DC 0.89 to 0.98 of the frames' cells right on average, on it 0.94 to 0.99, two or
// more off 0.99; filled, 0.99 at every place). The DC is where the tuning and the carrier loop put it (status()'s
// carrier: on the owner's 540p60 recording at 114.9, where the given offset alone says 119.5); a carrier either way
// only changes which is filled. (The band's end carriers are never that near: the tuning puts the DC within 2.5 MHz of
// the channel's centre.)
int dc_comb(float dc) {
  const int n = int(std::lround((dc + 444) / 8));  // the comb carriers are -444 + 8 n
  return n > 0 && n < 111 && std::abs(float(-444 + 8 * n) - dc) <= 1.5f ? n : -1;
}

struct Turn {  // exp(i t)
  float r = 1, i = 0;  // (no turn)
};

// The channel's turn from one comb carrier to the next, over the band: the rotations' turns squared (their roots'
// signs drop out) summed, and its half angle (|t| < pi / 2). It is mostly the FFT window's place in the prefix
// (MEASURED, degrees a gap: -45 on the synthetic transmitter's 540p60; -52 and -59 on the two antennas of the owner's
// 540p60 recording, -42 and -54 on a 540p90 one).
Turn mean_turn(const float *ur, const float *ui) {
  float sr = 0, si = 0;
  for (int n = 0; n < 111; n++) {
    const float ar = ur[n + 1] * ur[n] + ui[n + 1] * ui[n], ai = ui[n + 1] * ur[n] - ur[n + 1] * ui[n];
    sr += ar * ar - ai * ai, si += 2 * ar * ai;
  }
  const float m = std::sqrt(sr * sr + si * si), c = m > 0 ? sr / m : 1.0f;
  return {std::sqrt(std::max(0.0f, (1 + c) / 2)), std::copysign(std::sqrt(std::max(0.0f, (1 - c) / 2)), si)};
}

// Comb carrier n (dc_comb's) taken from its two neighbours: the DC canceller's notch turns the channel there by up to
// 90 degrees against them (and takes most of its power on the carrier itself), so unwrap took the root on the far
// side there now and then, and every carrier from there to the band's centre was equalized upside down (the continual
// pilots' vote per band half then turns the larger part right). Its rotation is the mean of its neighbours' each
// turned one gap towards it by the mean turn t (the far one's root: the one within pi / 2 of the near one turned by two
// gaps), its amplitude theirs.
void fill_from_neighbours(int n, Turn t, float *amp, float *ur, float *ui) {
  const int a = n - 1, b = n + 1;
  const float tr = t.r, ti = t.i, t2r = tr * tr - ti * ti, t2i = 2 * tr * ti;
  const float s = ur[b] * (ur[a] * t2r - ui[a] * t2i) + ui[b] * (ur[a] * t2i + ui[a] * t2r) < 0 ? -1.0f : 1.0f;
  const float rr = ur[a] * tr - ui[a] * ti + s * (ur[b] * tr + ui[b] * ti);
  const float ri = ur[a] * ti + ui[a] * tr + s * (ui[b] * tr - ur[b] * ti);
  const float m = std::sqrt(rr * rr + ri * ri);
  if (m > 0) ur[n] = rr / m, ui[n] = ri / m;
  amp[n] = (amp[a] + amp[b]) / 2;
}

// The rotations unwrapped over the comb carriers (np.unwrap of their angles): of each carrier's two roots, the one
// within pi / 2 of the last one turned on by t (no turn: of the last one itself, kepyur's; called with Turn{}, the
// compiler takes the turn's products out). A root on the far side of the last one (as that was found) flips this one
// and the rest.
void unwrap(float *ur, float *ui, Turn t) {
  float pr = ur[0], pi = ui[0], sign = 1;
  for (int n = 1; n < 112; n++) {
    const float d = (ur[n] * pr + ui[n] * pi) * t.r + (ui[n] * pr - ur[n] * pi) * t.i;
    pr = ur[n], pi = ui[n];
    sign = d < 0 ? -sign : sign;
    ur[n] *= sign, ui[n] *= sign;
  }
}

}  // namespace

void channel_gain(const float *h2r, const float *h2i, const float *cnt, float dc, Band band, float *amp, float *ur, float *ui,
                  float *g_re, float *g_im, float *a2) {
  // channel per comb carrier from the scattered pilots (z^2: their sign is unknown), interpolated over carriers:
  // amplitude sqrt |h2| and rotation exp(i a / 2), a = arg h2 unwrapped over the carriers (np.unwrap), without
  // atan2: the rotation is a square root of h2 / |h2|, and unwrapping keeps neighbouring angles within pi, so
  // neighbouring rotations within pi / 2 of each other: of the two roots, the one nearer the last
  // (everything per comb carrier is a plain float loop over all 112, so it vectorises)
  for (int n = 0; n < 112; n++) {
    const float hr = cnt[n] > 0 ? h2r[n] / cnt[n] : 1.0f, hi = cnt[n] > 0 ? h2i[n] / cnt[n] : 0.0f;
    const float m = std::sqrt(hr * hr + hi * hi), c = m > 0 ? hr / m : 1.0f;
    amp[n] = std::sqrt(m);
    ur[n] = std::sqrt(std::max(0.0f, (1 + c) / 2)), ui[n] = std::copysign(std::sqrt(std::max(0.0f, (1 - c) / 2)), hi);  // the half angle
  }
  // The comb carrier next to the adapter's DC is taken from its neighbours. And in the narrow band the rotations are
  // unwrapped along the channel's mean turn, not against no turn: with the channel turning by -45 to -60 degrees a
  // gap (MEASURED: -52 and -59 on the owner's 540p60 recording's antennas), unwrapping against no turn had 30 to 45
  // degrees on one side before it took the wrong root, and noise took it (MEASURED on that recording with noise added
  // to 8 dB, 8 seeds, Combine: 57 frames of 472 went static from a row down with the comb carrier by the DC filled
  // and the unwrapping against no turn, none with this). (Not yet in the wide band: there it moved 17 of 37 recorded
  // cases, most for the better but not all.)
  const int fill = dc_comb(dc);
  const bool along = band == Band::Narrow;
  const Turn turn = along || fill >= 0 ? mean_turn(ur, ui) : Turn{};
  if (fill >= 0) fill_from_neighbours(fill, turn, amp, ur, ui);
  amp[112] = amp[111];
  if (along) unwrap(ur, ui, turn);
  else unwrap(ur, ui, Turn{});
  // linear in between comb carriers (np.interp), amplitude and angle: carrier i of a gap of 8 is multiplied by
  // exp(-i rot) x step^i / amplitude
  // step = exp(-i (rot[n + 1] - rot[n]) / 8): the 8th root of the turn to the next comb carrier (within pi / 2, so
  // three half angles)
  float sr[112], si[112];
  for (int n = 0; n < 111; n++) sr[n] = ur[n + 1] * ur[n] + ui[n + 1] * ui[n], si[n] = ui[n + 1] * ur[n] - ur[n + 1] * ui[n];
  sr[111] = 1, si[111] = 0;
  for (int k = 0; k < 3; k++)
    for (int n = 0; n < 112; n++) {
      const float c = sr[n];
      sr[n] = std::sqrt(std::max(0.0f, (1 + c) / 2)), si[n] = std::copysign(std::sqrt(std::max(0.0f, (1 - c) / 2)), si[n]);
    }
  // the gains of carriers 0-3 and 4-7 of every gap (the second four are the first times step^4), four at a time
  // over the gaps, then laid out along the band
  float lo_r[448], lo_i[448], hi_r[448], hi_i[448];
  for (int n = 0; n < 112; n++) {
    const float da = (amp[n + 1] - amp[n]) / 8, s1r = sr[n], s1i = -si[n];
    const float s2r = s1r * s1r - s1i * s1i, s2i = 2 * s1r * s1i, s4r = s2r * s2r - s2i * s2i, s4i = 2 * s2r * s2i;
    float pr = ur[n], pi = -ui[n];
    for (int i = 0; i < 4; i++) {
      const float qr = pr * s4r - pi * s4i, qi = pr * s4i + pi * s4r;
      const float inv = 1.0f / (amp[n] + da * float(i) + 1e-30f), inv4 = 1.0f / (amp[n] + da * float(i + 4) + 1e-30f);
      lo_r[4 * n + i] = pr * inv, lo_i[4 * n + i] = pi * inv, hi_r[4 * n + i] = qr * inv4, hi_i[4 * n + i] = qi * inv4;
      const float t = pr * s1r - pi * s1i;
      pi = pr * s1i + pi * s1r, pr = t;
    }
  }
  for (int n = 0; n < 112; n++) {
    std::memcpy(&g_re[8 * n], &lo_r[4 * n], 4 * sizeof(float)), std::memcpy(&g_re[8 * n + 4], &hi_r[4 * n], 4 * sizeof(float));
    std::memcpy(&g_im[8 * n], &lo_i[4 * n], 4 * sizeof(float)), std::memcpy(&g_im[8 * n + 4], &hi_i[4 * n], 4 * sizeof(float));
  }
  if (a2)
    for (int n = 0; n < 112; n++) {
      const float da = (amp[n + 1] - amp[n]) / 8;
      for (int i = 0; i < 8; i++) a2[8 * n + i] = (amp[n] + da * float(i)) * (amp[n] + da * float(i));
    }
}

}  // namespace hdz
