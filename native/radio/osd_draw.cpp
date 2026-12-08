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
  for (int r = 0; r < rows; r++)
    for (int c = 0; c < cols; c++) {
      const int v = osd.cell[r][c] & (kGlyphs - 1);
      if (v == 0) continue;
      const uint32_t *g = &font->px[size_t(v) * kGlyphH * kGlyphW];
      // the cell's pixels in the picture, each from the glyph's pixel under its middle
      const int px0 = int((ox + c * kGlyphW) * sx), px1 = int((ox + (c + 1) * kGlyphW) * sx);
      const int py0 = int((oy + r * kGlyphH) * sy), py1 = int((oy + (r + 1) * kGlyphH) * sy);
      for (int y = std::max(py0, from); y < std::min(py1, to); y++) {
        const int gy = std::min(kGlyphH - 1, int((y - py0 + 0.5f) / sy));
        uint8_t *row = rgbx + size_t(y) * w * 4;
        for (int x = std::max(px0, 0); x < std::min(px1, w); x++) {
          const uint32_t p = g[gy * kGlyphW + std::min(kGlyphW - 1, int((x - px0 + 0.5f) / sx))];
          if (p) std::memcpy(row + 4 * x, &p, 4);
        }
      }
    }
}

}  // namespace kp
