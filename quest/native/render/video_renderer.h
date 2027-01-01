// Draw one picture on the Quest video surface using OpenGL ES 3. Aspect, fit and scale determine
// the full view. The menu preview uses its own bounds. The NO SIGNAL card replaces missing video.
//
// The caller makes a context current and calls init(), upload() and draw() on the same thread.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include "layer_texture.h"
#include "picture_layout.h"

namespace kp {

// The view settings: how the picture is laid out on the screen.
struct ViewOpts {
  float aspect = 4.f / 3;  // the shape the picture is shown at: 4:3, or 16:9 for a widescreen camera
  Fit fit = Fit::Fit;
  float scale = 1;         // the picture's size against what `fit` gives, about its window's centre
};

// The menu's preview: where it is on the viewport, and its corners' radius (pixels).
struct Preview {
  Rect box{0, 0, 0, 0};
  float radius = 0;
};

// Screen supplies the preview position, picture brightness and card label for each draw.
struct Scene {
  Preview preview;
  float inset = 0;     // 0 = the picture where the view settings put it ... 1 = in the preview, laid out there by
                       // aspect and fit alone, black all round; in between it moves. The card is dimmed there,
                       // under the menu's status.
  bool live = true;    // show the card when the receiver has no live picture
  float bright = 1;    // brightness of the video only, independent of the card and controls
  std::string label;   // what the card says: the chosen channel ("R8"), or "" for NO SIGNAL
};

class VideoRenderer {
public:
  // With a current ES 3 context. False if a shader does not build.
  bool init();
  // Frees the GL objects (context current), or forgets them (context already gone).
  void destroy(bool context_alive = true);
  // A new frame: 4 bytes per pixel, R G B X, top row first (kp::Frame). Only its rows [y0, y1) have changed since
  // the last upload (y1 < 0: to the bottom; low latency, PictureOpts::strips): only those go to the GPU, unless the
  // frame's size has changed too. A failed allocation leaves no picture until a later upload succeeds.
  void upload(const uint8_t *rgbx, int width, int height, int y0 = 0, int y1 = -1);
  // What is shown over the picture from now on (HDZero's OSD), stretched over all of it; null: nothing.
  void set_layer(std::shared_ptr<const PictureLayer> layer) { _layer = std::move(layer); }
  // The picture's lines [lo, hi), without the layer, into the same lines of another texture of its size (of any
  // context of the share group), on the GPU. False: not that size, or no picture.
  bool copy_lines(unsigned texture, int width, int height, int lo, int hi);
  void clear();  // no picture: the NO SIGNAL card until the next upload
  // Clear the next window back buffer early. Only between a successful
  // buffered swap and the next draw, with no other writer to this surface.
  void prepare_window();
  // True if the video quad was drawn. A failed upload can leave the card on a live stream.
  bool draw(int view_w, int view_h, const ViewOpts &view, const Scene &scene);
  // After a surface change, the new window still needs its first clear.
  void forget_drawn() { _window_prepared = false; }

private:
  bool allocate_picture(const uint8_t *rgbx, int width, int height, int y0, int y1);
  void ensure_card(float aspect, const std::string &label);
  // A shader program and its uniforms
  struct Program {
    unsigned id = 0;
    int rect = -1, size = -1, gain = -1, bicubic = -1, clip = -1, radius = -1;
  };
  // Where a picture goes: its rectangle in clip space, its window in framebuffer pixels, the window's corners
  struct Place {
    float rect[4], clip[4], radius;
  };
  static Program make_program(bool layered, bool rectangular = false);
  void quad(const Program &p, const Place &at, unsigned tex, int tex_w, int tex_h, float gain, bool bicubic);

  std::shared_ptr<const PictureLayer> _layer;
  LayerTexture _layer_tex;
  unsigned _copy_fbo = 0;
  Program _plain, _layered;  // a picture or the card; a picture with _layer over it
  Program _rectangular;      // optional bicubic video without rounded corners or an overlay
  unsigned _vbo = 0, _vao = 0, _tex = 0, _card = 0;
  int _tex_w = 0, _tex_h = 0, _card_w = 0;
  // Only after a failed resize. Subsequent strip buffers are valid inside their changed rows alone.
  struct Retry {
    int w = 0, h = 0;
    std::unique_ptr<uint8_t[]> pixels;
  } _retry;
  std::string _card_label;  // what the card made says
  bool _have = false, _window_prepared = false;
};

}  // namespace kp
