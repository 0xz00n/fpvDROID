// fpvDROID video renderer. See video_renderer.h.
#include "video_renderer.h"

#include <GLES3/gl3.h>

#include <algorithm>
#include <cmath>
#include <new>
#include <vector>

#include "gl_program.h"
#include "log.h"
#include "no_signal.h"

namespace kp {

namespace {

constexpr int kLayerUnit = 1;  // the texture unit of what lies over the picture
constexpr int kCardHeight = 720;

const char *kQuadVs = R"(
layout(location = 0) in vec2 a_pos;   // 0..1, y down
uniform vec4 u_rect;                  // left, top, right, bottom in clip space
out vec2 v_uv;
void main() {
  v_uv = a_pos;
  gl_Position = vec4(mix(u_rect.x, u_rect.z, a_pos.x), mix(u_rect.y, u_rect.w, a_pos.y), 0.0, 1.0);
}
)";

// Five-tap Catmull-Rom filtering for video and the enlarged NO SIGNAL card.
// Each pair of inner weights shares one bilinear fetch from the full-size level.
// The four omitted corners contribute at most 1/64 of the total weight.
// Its window may have round corners (the menu's preview): outside them nothing, along them a pixel's share of it, for
// the black it is drawn on.
// With LAYERED, a program of its own: what lies over the picture (HDZero's OSD, a PictureLayer) laid on it, one more
// sample a pixel. The program without it is the one every other picture is drawn with, as it was.
const char *kVideoFs = R"(
precision highp float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_size;      // texture size in texels
uniform float u_gain;
uniform int u_bicubic;
uniform vec4 u_clip;      // the window, in framebuffer pixels from the bottom left: x0 y0 x1 y1
uniform float u_radius;   // its corners' radius, pixels
#ifdef LAYERED
uniform sampler2D u_layer;  // over the whole picture, each pixel clear (0, 0, 0, 0) or opaque
#endif
out vec4 o_col;
vec3 bicubic(vec2 uv) {
  vec2 pos = uv * u_size;
  vec2 p1 = floor(pos - 0.5) + 0.5;
  vec2 f = pos - p1;
  vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
  vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
  vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
  vec2 w3 = f * f * (-0.5 + 0.5 * f);
  vec2 w12 = w1 + w2;
  vec2 t0 = (p1 - 1.0) / u_size;
  vec2 t3 = (p1 + 2.0) / u_size;
  vec2 t12 = (p1 + w2 / w12) / u_size;
  float up = w12.x * w0.y, left = w0.x * w12.y, mid = w12.x * w12.y, right = w3.x * w12.y, down = w12.x * w3.y;
  vec3 c = textureLod(u_tex, vec2(t12.x, t0.y), 0.0).rgb * up
         + textureLod(u_tex, vec2(t0.x, t12.y), 0.0).rgb * left
         + textureLod(u_tex, vec2(t12.x, t12.y), 0.0).rgb * mid
         + textureLod(u_tex, vec2(t3.x, t12.y), 0.0).rgb * right
         + textureLod(u_tex, vec2(t12.x, t3.y), 0.0).rgb * down;
  return clamp(c / (up + left + mid + right + down), 0.0, 1.0);
}
float inside() {
  if (u_radius <= 0.0) return 1.0;
  vec2 hs = 0.5 * (u_clip.zw - u_clip.xy);
  vec2 q = abs(gl_FragCoord.xy - 0.5 * (u_clip.xy + u_clip.zw)) - hs + u_radius;
  return clamp(0.5 - (length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - u_radius), 0.0, 1.0);
}
void main() {
#ifdef RECTANGULAR_VIDEO
  // The Quest video surface is rectangular. Specialize away the discard
  // and filtering branch without changing the five texture samples.
  o_col = vec4(bicubic(v_uv) * u_gain, 1.0);
#else
  float a = inside();
  if (a <= 0.0) discard;
  vec3 c = u_bicubic != 0 ? bicubic(v_uv) : texture(u_tex, v_uv).rgb;
#ifdef LAYERED
  vec4 l = texture(u_layer, v_uv);
  c = c * (1.0 - l.a) + l.rgb;
#endif
  o_col = vec4(c * (u_gain * a), 1.0);
#endif
}
)";

void tex_params(GLint min_filter) {
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

Rect lerp(const Rect &a, const Rect &b, float t) {
  return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.w + (b.w - a.w) * t, a.h + (b.h - a.h) * t};
}

}  // namespace

VideoRenderer::Program VideoRenderer::make_program(bool layered, bool rectangular) {
  Program p;
  p.id = gl_program(kQuadVs, layered ? "#define LAYERED\n" : rectangular ? "#define RECTANGULAR_VIDEO\n" : "", kVideoFs);
  if (!p.id) return p;
  const auto at = [&](const char *name) { return glGetUniformLocation(p.id, name); };
  p.rect = at("u_rect"), p.size = at("u_size"), p.gain = at("u_gain");
  p.bicubic = at("u_bicubic"), p.clip = at("u_clip"), p.radius = at("u_radius");
  glUseProgram(p.id);
  glUniform1i(at("u_tex"), 0);
  if (layered) glUniform1i(at("u_layer"), kLayerUnit);
  return p;
}

bool VideoRenderer::init() {
  _plain = make_program(false);
  _layered = make_program(true);
  if (!_plain.id) return false;
  if (!_layered.id) KP_LOGE("render: no OSD over the picture (its shader did not build)");
  _rectangular = make_program(false, true);
  static const float quad[] = {0, 0, 1, 0, 0, 1, 1, 1};
  glGenVertexArrays(1, &_vao);
  glBindVertexArray(_vao);
  glGenBuffers(1, &_vbo);
  glBindBuffer(GL_ARRAY_BUFFER, _vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  glGenTextures(1, &_tex);
  glBindTexture(GL_TEXTURE_2D, _tex);
  tex_params(GL_LINEAR);
  _tex_w = _tex_h = 0;
  _card = 0;
  _card_w = 0;
  _have = false;
  return true;
}

void VideoRenderer::destroy(bool context_alive) {
  forget_drawn();
  _layer_tex.destroy(context_alive);
  if (context_alive) {
    if (_copy_fbo) glDeleteFramebuffers(1, &_copy_fbo);
    if (_plain.id) glDeleteProgram(_plain.id);
    if (_layered.id) glDeleteProgram(_layered.id);
    if (_rectangular.id) glDeleteProgram(_rectangular.id);
    if (_vbo) glDeleteBuffers(1, &_vbo);
    if (_vao) glDeleteVertexArrays(1, &_vao);
    if (_tex) glDeleteTextures(1, &_tex);
    if (_card) glDeleteTextures(1, &_card);
  }
  _plain = _layered = _rectangular = {};
  _copy_fbo = 0;
  _vbo = _vao = _tex = _card = 0;
  _tex_w = _tex_h = _card_w = 0;
  _retry = {};
  _card_label.clear();
  _have = false;
}

bool VideoRenderer::allocate_picture(const uint8_t *rgbx, int width, int height, int y0, int y1) {
  const size_t stride = size_t(width) * 4, bytes = stride * height;
  // PictureHandover supplies a complete image on resize, then alternates
  // buffers. On retry only merge the rows owned by this upload.
  if (_retry.w != width || _retry.h != height) _retry = {};
  y0 = std::clamp(y0, 0, height);
  y1 = y1 < 0 ? height : std::clamp(y1, y0, height);
  if (_retry.w && (y0 || y1 != height)) {
    // If even the CPU copy failed, leave unknown rows black.
    if (!_retry.pixels) _retry.pixels.reset(new (std::nothrow) uint8_t[bytes]());
    if (!_retry.pixels) return false;
    std::copy_n(rgbx + y0 * stride, (y1 - y0) * stride, _retry.pixels.get() + y0 * stride);
    rgbx = _retry.pixels.get();
  }
  // A pending error from the preceding draw must not invalidate a successful resize.
  (void)glGetError();
  glBindTexture(GL_TEXTURE_2D, _tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgbx);
  if (glGetError() != GL_NO_ERROR) {
    _tex_w = _tex_h = 0;
    forget_drawn();
    _retry.w = width;
    _retry.h = height;
    if (!_retry.pixels) _retry.pixels.reset(new (std::nothrow) uint8_t[bytes]);
    if (_retry.pixels && rgbx != _retry.pixels.get()) std::copy_n(rgbx, bytes, _retry.pixels.get());
    return false;
  }
  _retry = {};
  _tex_w = width;
  _tex_h = height;
  return true;
}

void VideoRenderer::upload(const uint8_t *rgbx, int width, int height, int y0, int y1) {
  if (!_tex || !rgbx || width <= 0 || height <= 0) return;
  if (width != _tex_w || height != _tex_h) {
    _have = allocate_picture(rgbx, width, height, y0, y1);
    return;
  }
  glBindTexture(GL_TEXTURE_2D, _tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  y0 = std::clamp(y0, 0, height);
  y1 = y1 < 0 ? height : std::clamp(y1, y0, height);
  if (y1 > y0)
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, width, y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE,
                    rgbx + static_cast<size_t>(y0) * width * 4);
  _have = true;
}

bool VideoRenderer::copy_lines(unsigned texture, int width, int height, int lo, int hi) {
  if (!_have || width != _tex_w || height != _tex_h || lo < 0 || lo >= hi || hi > height) return false;
  if (!_copy_fbo) glGenFramebuffers(1, &_copy_fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, _copy_fbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, _tex, 0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, lo, 0, lo, width, hi - lo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  return glGetError() == GL_NO_ERROR;
}

void VideoRenderer::clear() {
  _have = false;
  _retry = {};
  _layer.reset();
}

// The NO SIGNAL card at the picture's shape (its words keep theirs), made on the CPU once per shape and per
// channel: 720 lines, with smaller levels for the preview, where it is shown at a fraction of that.
void VideoRenderer::ensure_card(float aspect, const std::string &label) {
  const int w = std::clamp(static_cast<int>(std::lround(kCardHeight * std::max(aspect, 0.1f))), 360, 1920);
  if (_card && w == _card_w && label == _card_label) return;
  std::vector<uint8_t> px;
  no_signal_card(px, w, kCardHeight, label);
  _card_label = label;
  if (!_card) glGenTextures(1, &_card);
  glBindTexture(GL_TEXTURE_2D, _card);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, kCardHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glGenerateMipmap(GL_TEXTURE_2D);
  tex_params(GL_LINEAR_MIPMAP_LINEAR);
  _card_w = w;
}

// One texture into its window (the scissor already set).
void VideoRenderer::quad(const Program &p, const Place &at, unsigned tex, int tex_w, int tex_h, float gain,
                         bool bicubic) {
  glUseProgram(p.id);
  glUniform4fv(p.rect, 1, at.rect);
  glUniform4fv(p.clip, 1, at.clip);
  glUniform1f(p.radius, at.radius);
  glBindTexture(GL_TEXTURE_2D, tex);
  glUniform2f(p.size, static_cast<float>(tex_w), static_cast<float>(tex_h));
  glUniform1f(p.gain, gain);
  glUniform1i(p.bicubic, bicubic ? 1 : 0);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void VideoRenderer::prepare_window() {
  // The first write may have to dequeue a buffer. Leave the commands
  // pending for the next draw and swap, without a flush or GPU wait.
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  _window_prepared = true;
}

bool VideoRenderer::draw(int view_w, int view_h, const ViewOpts &o, const Scene &s) {
  if (view_w <= 0 || view_h <= 0) return false;
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, view_w, view_h);
  if (!_window_prepared) {
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
  }
  _window_prepared = false;
  if (!_plain.id) return false;
  const bool live = _have && s.live;
  if (!live) {
    ensure_card(o.aspect, s.label);
    if (!_card) return false;
  }

  const Rect &box = s.preview.box;
  const float t = std::clamp(s.inset, 0.f, 1.f);
  // in the preview the card is dimmed, so that the menu's status reads over it
  constexpr float kCardInPreview = 0.4f;
  const float card_level = 1 - (1 - kCardInPreview) * t;
  const float vw = static_cast<float>(view_w), vh = static_cast<float>(view_h);
  const bool layered = _layered.id && _layer_tex.bind(_layer, kLayerUnit);
  glActiveTexture(GL_TEXTURE0);
  glBindVertexArray(_vao);
  // Move the clipping window and picture together. The preview ignores full-view zoom.
  const Rect home{0, 0, vw, vh};
  const Rect full = layout(home, o.aspect, o.fit, std::max(o.scale, 0.01f));
  const Rect small = layout(box, o.aspect, o.fit, 1);
  const Rect win = lerp(home, box, t);
  const Rect r = lerp(full, small, t);
  const long sx0 = std::lround(win.x), sx1 = std::lround(win.x + win.w);
  const long sy0 = std::lround(vh - win.y - win.h), sy1 = std::lround(vh - win.y);
  if (sx1 <= sx0 || sy1 <= sy0 || r.w <= 0 || r.h <= 0) return false;
  glEnable(GL_SCISSOR_TEST);
  glScissor(static_cast<GLint>(sx0), static_cast<GLint>(sy0), static_cast<GLsizei>(sx1 - sx0),
            static_cast<GLsizei>(sy1 - sy0));
  const Place at{{2 * r.x / vw - 1, 1 - 2 * r.y / vh, 2 * (r.x + r.w) / vw - 1, 1 - 2 * (r.y + r.h) / vh},
                 {win.x, vh - win.y - win.h, win.x + win.w, vh - win.y},
                 std::min(s.preview.radius * t, 0.5f * std::min(win.w, win.h))};
  if (live) {
    const auto &program = layered ? _layered : (_rectangular.id && at.radius <= 0 ? _rectangular : _plain);
    quad(program, at, _tex, _tex_w, _tex_h, std::clamp(s.bright, 0.f, 1.f), true);
  } else {
    quad(_plain, at, _card, _card_w, kCardHeight, card_level, r.w >= _card_w);
  }
  glDisable(GL_SCISSOR_TEST);
  return live;
}

}  // namespace kp
