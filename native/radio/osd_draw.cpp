#include "osd_draw.h"

#include <algorithm>
#include <cstring>

namespace kp {

bool OsdPainter::set_font(const uint32_t *argb, int w, int h) {
  if (!argb || w < kGlyphsAcross * kGlyphW || h < (kGlyphs / kGlyphsAcross) * kGlyphH) return false;
  auto f = std::make_shared<Font>();
  f->px.resize(size_t(kGlyphs) * kGlyphH * kGlyphW);
  for (int g = 0; g < kGlyphs; g++)
    for (int y = 0; y < kGlyphH; y++)
      for (int x = 0; x < kGlyphW; x++) {
        const uint32_t p = argb[size_t(g / kGlyphsAcross * kGlyphH + y) * w + g % kGlyphsAcross * kGlyphW + x];
        const uint32_t rgb = p & 0xffffff;
        f->px[(size_t(g) * kGlyphH + y) * kGlyphW + x] =
            rgb == 0x7f7f7f || (p >> 24) == 0 ? 0 : 0xff000000u | (rgb & 0xff) << 16 | (rgb & 0xff00) | rgb >> 16;
      }
  std::lock_guard<std::mutex> l(_m);
  _font = std::move(f);
  return true;
}

bool OsdPainter::has_font() const {
  std::lock_guard<std::mutex> l(_m);
  return _font != nullptr;
}

void OsdPainter::draw(const hdz::Osd &osd, uint8_t *rgbx, int w, int h, int y0, int y1) const {
  std::shared_ptr<const Font> font;
  {
    std::lock_guard<std::mutex> l(_m);
    font = _font;
  }
  if (!font || osd.cols <= 0 || osd.rows <= 0 || w <= 0 || h <= 0) return;
  // the goggles' 1280 x 720 screen on this picture: as tall, squeezed to its width
  const float sx = w / 1280.f, sy = h / 720.f;
  const int ox = osd.cols == 50 ? 20 : 640 - osd.cols * kGlyphW / 2;
  const int oy = osd.rows == 18 ? 40 : 360 - osd.rows * kGlyphH / 2;
  const int from = std::max(y0, 0), to = std::min(y1, h);
  const int rows = std::min(osd.rows, int(hdz::Osd::ROWS)), cols = std::min(osd.cols, int(hdz::Osd::COLS));
  // the cells' edges in the picture: column c is pixels px[c] to px[c + 1], row r lines py[r] to py[r + 1]
  int px[hdz::Osd::COLS + 1], py[hdz::Osd::ROWS + 1], wide = 0, tall = 0;
  for (int c = 0; c <= cols; c++) px[c] = int((ox + c * kGlyphW) * sx);
  for (int r = 0; r <= rows; r++) py[r] = int((oy + r * kGlyphH) * sy);
  for (int c = 0; c < cols; c++) wide = std::max(wide, px[c + 1] - px[c]);
  for (int r = 0; r < rows; r++) tall = std::max(tall, py[r + 1] - py[r]);
  // A cell's pixel shows the glyph's pixel under its middle: which glyph column for the cell's d-th column (gx[d]),
  // which glyph line for its d-th line (gy[d]). The same for every cell, so worked out once a call: with the two
  // divisions done for every pixel a screen of characters took twice as long to draw.
  uint8_t small[256];
  std::vector<uint8_t> large;  // (for a picture several times the goggles' screen: none of HDZero's)
  uint8_t *gx = small;
  if (wide + tall > int(sizeof small)) large.resize(size_t(wide) + tall), gx = large.data();
  uint8_t *gy = gx + wide;
  for (int d = 0; d < wide; d++) gx[d] = uint8_t(std::min(kGlyphW - 1, int((d + 0.5f) / sx)));
  for (int d = 0; d < tall; d++) gy[d] = uint8_t(std::min(kGlyphH - 1, int((d + 0.5f) / sy)));
  for (int r = 0; r < rows; r++) {
    const int ya = std::max(py[r], from), yb = std::min(py[r + 1], to);
    if (ya >= yb) continue;  // a row outside these lines
    for (int c = 0; c < cols; c++) {
      const int v = osd.cell[r][c] & (kGlyphs - 1);
      if (v == 0) continue;
      const uint32_t *g = &font->px[size_t(v) * kGlyphH * kGlyphW];
      const int xa = std::max(px[c], 0), xb = std::min(px[c + 1], w);
      if (xa >= xb) continue;
      for (int y = ya; y < yb; y++) {
        const uint32_t *line = g + gy[y - py[r]] * kGlyphW;
        const uint8_t *col = gx + (xa - px[c]);
        uint8_t *at = rgbx + (size_t(y) * w + xa) * 4, *const end = at + size_t(xb - xa) * 4;
        // no branch on a pixel being transparent (as good as random along a glyph's line): the picture's own pixel
        // is written back
        for (; at != end; at += 4, col++) {
          uint32_t p;
          std::memcpy(&p, at, 4);
          if (const uint32_t q = line[*col]) p = q;
          std::memcpy(at, &p, 4);
        }
      }
    }
  }
}

}  // namespace kp
