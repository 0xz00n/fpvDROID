// fpvDROID decoder: one line of video into a row of pixels. See line_draw.h.
#include "line_draw.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "pixels.h"

namespace kp {

LineDrawer::LineDrawer(int width, double fs) : _w(width), _fs(fs) {}

void LineDrawer::set_std(const VideoStd &s) {
  _a0 = s.window.start_us * 1e-6 * _fs;
  _aw = s.window.width_us * 1e-6 * _fs;
  _pal = &s == &kPal;
  // The draw loops take four pixels at a time and may start anywhere (draw), so their last four can reach up
  // to kPad pixels past the row's end: everything they read per pixel has that many more entries, which are
  // worked out like the others and never stored.
  _prev_u.assign(_w + kPad, 0.f);
  _prev_v.assign(_w + kPad, 0.f);
  const size_t cells = static_cast<size_t>(_w / kCalmStep + 2);  // (and one past the last, for the sums)
  _sum_u.assign(cells, 0.f);
  _sum_v.assign(cells, 0.f);
  _calm_u.assign(cells, 0.f);
  _calm_v.assign(cells, 0.f);
  _calm_k = -2;
  _px_off.resize(_w + kPad);
  for (int x = 0; x < _w + kPad; x++) _px_off[x] = _aw * x / _w;
}

// Without colour: each pixel the luma between the two samples either side, then to bytes. The interpolation and
// the conversion go four pixels at a time as vectors; the samples are fetched one by one (there is no gather).
void LineDrawer::draw_grey(uint32_t *row, const SampleRings &R, double base, float yscale, int x0, int x1,
                           const DrawParams &p) {
  const double *xo = _px_off.data();
  const float *lr = R.luma.data();
  const size_t mask = R.mask;
  const float sg = p.sign, sb = p.sign * p.blank;
  // pixels x .. x + 3; the last four may reach past x1: the first cnt are stored
  for (int x = x0; x < x1; x += 4) {
    const int cnt = std::min(4, x1 - x);
    v4f a, b, f;
    for (int q = 0; q < 4; q++) {
      const double p = base + xo[x + q];
      const int64_t i0 = static_cast<int64_t>(p);
      f[q] = static_cast<float>(p - i0);
      a[q] = lr[i0 & mask];
      b[q] = lr[(i0 + 1) & mask];
    }
    const v4u px = grey_px(sg * (a + (b - a) * f - sb) * yscale);
    store_lanes(row + x, px, cnt);
  }
}

// In colour: as draw_grey. Chroma is interpolated like luma, turned onto the burst's phase and scaled, PAL-D
// averaged with the line before, and converted to RGB.
void LineDrawer::draw_colour(uint32_t *row, const SampleRings &R, double base, float yscale, std::complex<float> rot,
                             float k_uv, bool pal_v, int x0, int x1, const DrawParams &p) {
  using cf = std::complex<float>;
  const double cdel = p.cdel;
  const bool pal = _pal;
  const double *xo = _px_off.data();
  const float *lr = R.luma.data();
  const cf *chr = R.chroma.data();
  const size_t mask = R.mask;
  float *pu = _prev_u.data(), *pv = _prev_v.data();
  const float sg = p.sign, sb = p.sign * p.blank, rr = rot.real(), ri = rot.imag();
  // PAL-D keeps each pixel's U/V for the next line, all four of a group at a time: what the last group puts
  // past x1 is not this line's, and the entries there are put back afterwards.
  float after_u[kPad], after_v[kPad];
  if (pal) {
    std::memcpy(after_u, pu + x1, sizeof after_u);
    std::memcpy(after_v, pv + x1, sizeof after_v);
  }
  // pixels x .. x + 3; the last four may reach past x1: the first cnt are stored
  for (int x = x0; x < x1; x += 4) {
    const int cnt = std::min(4, x1 - x);
    v4f a, b, f, c0r, c0i, c1r, c1i, fc;
    for (int q = 0; q < 4; q++) {
      const double p = base + xo[x + q];
      const int64_t i0 = static_cast<int64_t>(p);
      f[q] = static_cast<float>(p - i0);
      a[q] = lr[i0 & mask];
      b[q] = lr[(i0 + 1) & mask];
      const double pc = p + cdel;
      const int64_t j0 = static_cast<int64_t>(pc);
      fc[q] = static_cast<float>(pc - j0);
      const cf c0 = chr[j0 & mask], c1 = chr[(j0 + 1) & mask];
      c0r[q] = c0.real();
      c0i[q] = c0.imag();
      c1r[q] = c1.real();
      c1i[q] = c1.imag();
    }
    const v4f y = sg * (a + (b - a) * f - sb) * yscale;
    const v4f cre = c0r + (c1r - c0r) * fc, cim = c0i + (c1i - c0i) * fc;
    v4f u = -((cre * rr - cim * ri) * k_uv), v = -((cre * ri + cim * rr) * k_uv);
    if (pal) {
      if (pal_v) v = -v;
      v4f lu, lv;  // the line before
      std::memcpy(&lu, pu + x, sizeof lu);
      std::memcpy(&lv, pv + x, sizeof lv);
      std::memcpy(pu + x, &u, sizeof u);
      std::memcpy(pv + x, &v, sizeof v);
      u = 0.5f * (u + lu);
      v = 0.5f * (v + lv);
    }
    const v4u px = yuv_px(y, u, v);
    store_lanes(row + x, px, cnt);
  }
  if (pal) {
    std::memcpy(pu + x1, after_u, sizeof after_u);
    std::memcpy(pv + x1, after_v, sizeof after_v);
  }
}

// A noisy signal's colour (LineColour::calm). Its coloured snow is as fine as the chroma filter lets it be, a
// megahertz and more across, and another on every line; the picture's colours change slowly both ways. So U and V
// are taken at every kCalmStep-th pixel only (a cell: far finer than the smoothing), each cell's are the mean over
// calm.cells cells either side, and of that only the share calm.share is this line's: the rest is what the lines
// above it in the field had there (_calm_u, _calm_v, a cell each). Luma as ever, every pixel.
void LineDrawer::draw_colour_calm(uint32_t *row, const SampleRings &R, double base, float yscale, std::complex<float> rot,
                                  float k_uv, Calm calm, int x0, int x1, const DrawParams &p) {
  using cf = std::complex<float>;
  if (x1 <= x0) return;
  const double *xo = _px_off.data();
  const float *lr = R.luma.data();
  const cf *chr = R.chroma.data();
  const size_t mask = R.mask;
  const float rr = rot.real() * k_uv, ri = rot.imag() * k_uv;
  // the cells the pixels [x0, x1) lie in, [g0, g1]; this line's U and V summed from g0 up to each
  const int g0 = x0 / kCalmStep, g1 = (x1 - 1) / kCalmStep;
  float *su = _sum_u.data(), *sv = _sum_v.data();
  float au = 0, av = 0;
  for (int g = g0; g <= g1; g++) {
    su[g - g0] = au;
    sv[g - g0] = av;
    const double pc = base + xo[g * kCalmStep + kCalmStep / 2] + p.cdel;
    const int64_t j0 = static_cast<int64_t>(pc);
    const float fc = static_cast<float>(pc - j0);
    const cf c0 = chr[j0 & mask], c = c0 + (chr[(j0 + 1) & mask] - c0) * fc;
    au -= c.real() * rr - c.imag() * ri;
    av -= c.real() * ri + c.imag() * rr;
  }
  su[g1 + 1 - g0] = au;
  sv[g1 + 1 - g0] = av;
  float *pu = _calm_u.data(), *pv = _calm_v.data();
  for (int g = g0; g <= g1; g++) {
    const int a = std::max(g0, g - calm.cells), b = std::min(g1 + 1, g + calm.cells + 1);
    const float inv = 1.f / static_cast<float>(b - a);
    pu[g] += calm.share * ((su[b - g0] - su[a - g0]) * inv - pu[g]);
    pv[g] += calm.share * ((sv[b - g0] - sv[a - g0]) * inv - pv[g]);
  }
  const float sg = p.sign, sb = p.sign * p.blank;
  for (int x = x0; x < x1; x += 4) {
    const int cnt = std::min(4, x1 - x);
    v4f a, b, f, u, v;
    for (int q = 0; q < 4; q++) {
      const double at = base + xo[x + q];
      const int64_t i0 = static_cast<int64_t>(at);
      f[q] = static_cast<float>(at - i0);
      a[q] = lr[i0 & mask];
      b[q] = lr[(i0 + 1) & mask];
      const int g = std::min((x + q) / kCalmStep, g1);
      u[q] = pu[g];
      v[q] = pv[g];
    }
    const v4f y = sg * (a + (b - a) * f - sb) * yscale;
    const v4u px = yuv_px(y, u, v);
    store_lanes(row + x, px, cnt);
  }
}

void LineDrawer::draw(uint32_t *row, const SampleRings &R, const LineInfo &l, const DrawParams &p) {
  const float white = p.blank + 2.5f * (p.blank - p.tip);
  const float yscale = 1.f / (white - p.blank);
  // chroma -> U/V in luma units: the burst is 0.15/0.7 (PAL; NTSC 20/92.5) of black-to-white, and demodulated
  // chroma comes out as -(U + jV)/2 against a burst of +1/2 (see fpv_sim.py's composite())
  const LineColour &c = l.colour;
  const float k_uv = 0.215f / std::max(c.size, 1e-6f);
  const std::complex<float> rot = std::polar(1.f, static_cast<float>(-c.phase));
  // [x0, x1): the pixels whose samples are in the rings (a pixel's first sample only grows with x). The others,
  // a run at either end of the line, are black.
  const double base = l.ls + _a0;
  const auto first = [&](int x) { return static_cast<int64_t>(base + _px_off[x]); };
  int x0 = 0, x1 = _w;
  while (x0 < _w && !R.kept(first(x0), 8)) row[x0++] = 0xff000000u;
  while (x1 > x0 && !R.written(first(x1 - 1) + 8)) row[--x1] = 0xff000000u;
  if (c.on && c.calm.share > 0) {
    // (the first such line of a field, or after others, has no lines above it to go by)
    const bool next = l.field == _calm_field && l.k == _calm_k + 1;
    _calm_field = l.field;
    _calm_k = l.k;
    draw_colour_calm(row, R, base, yscale, rot, k_uv, {next ? c.calm.share : 1.f, c.calm.cells}, x0, x1, p);
  } else if (c.on) {
    draw_colour(row, R, base, yscale, rot, k_uv, c.v_switched, x0, x1, p);
  } else {
    draw_grey(row, R, base, yscale, x0, x1, p);
  }
}

}  // namespace kp
