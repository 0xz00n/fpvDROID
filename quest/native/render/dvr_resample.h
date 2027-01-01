// The DVR's resize across: the decoder's samples a line to the width that makes the clip's pixels square, so
// every player and editor shows the picture's shape without reading an aspect from the file. The lines stay as
// they are (they are the camera's own); across, the analog line is resampled with Lanczos-3, stretched when the
// clip is narrower (no aliasing). Measured on a strong NTSC recording through x265 at 5 Mb/s, seen full screen:
// 0.7 dB below the decoder's own raster with its aspect in the file; a plain GL_LINEAR blit lost 1.9 dB.
// A width that stays as it is is copied, sample by sample. What lies over the picture (PictureLayer: HDZero's OSD) is
// laid on after the resize, stretched as far (its hard edges would ring in the Lanczos kernel).
// The weights depend on the output column only: worked out once on the CPU, looked up by the shader.
#pragma once
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "gl_program.h"
#include "layer_texture.h"

namespace kp {

struct DvrResampleTaps {
  static constexpr int kTaps = 8;
  int first = 0;  // the input column of weight[0]; columns past an edge read the edge's
  std::array<float, kTaps> weight{};
};

// One entry an output column. Empty unless 3/4 <= out_w / in_w (the kernel then fits in kTaps) and out_w <= 4 in_w.
inline std::vector<DvrResampleTaps> dvr_resample_taps(int in_w, int out_w) {
  if (in_w < 1 || out_w < 1 || out_w * 4 < in_w * 3 || out_w > in_w * 4) return {};
  const double scale = double(in_w) / out_w, stretch = std::max(scale, 1.0), support = 3 * stretch;
  const auto lanczos3 = [](double x) {
    if (x == 0) return 1.0;
    if (std::abs(x) >= 3) return 0.0;
    const double px = 3.14159265358979323846 * x;
    return 3 * std::sin(px) * std::sin(px / 3) / (px * px);
  };
  std::vector<DvrResampleTaps> taps(out_w);
  for (int o = 0; o < out_w; ++o) {
    const double centre = (o + 0.5) * scale - 0.5;  // pixel centres line up at both edges
    auto &t = taps[o];
    t.first = static_cast<int>(std::floor(centre - support)) + 1;
    std::array<double, DvrResampleTaps::kTaps> w{};
    double sum = 0;
    for (int k = 0; k < DvrResampleTaps::kTaps; ++k) sum += w[k] = lanczos3((t.first + k - centre) / stretch);
    for (int k = 0; k < DvrResampleTaps::kTaps; ++k) t.weight[k] = static_cast<float>(w[k] / sum);
  }
  return taps;
}

// Lanczos-3 needs six samples when widening, up to eight when narrowing. Drop a trailing
// sample only if its actual normalized weight is exactly zero in every output column.
inline int dvr_resample_count(const std::vector<DvrResampleTaps> &taps) {
  for (int k = DvrResampleTaps::kTaps - 1; k >= 6; --k)
    for (const auto &t : taps)
      if (t.weight[k] != 0.f) return k + 1;
  return 6;
}

// A GLES 3 context's draw of the picture bound to GL_TEXTURE_2D on unit 0 (in_w samples a row) into the current
// draw framebuffer, out_w x out_h: the picture's rows first_row .. first_row + out_h - 1, its first at the top.
// layered: with the layer that LayerTexture has bound on unit kLayerUnit laid over the whole picture.
class DvrResample {
public:
  static constexpr int kLayerUnit = 2;
  bool init(int in_w, int first_row, int out_w, int out_h) {
    if (in_w < 1 || first_row < 0 || out_h < 1) return false;
    std::string defines;
    if (in_w != out_w) {
      const auto taps = dvr_resample_taps(in_w, out_w);
      if (taps.empty()) return false;
      upload_taps(taps, out_w);
      // One fixed loop bound for the clip. Still just the two programs, with and without OSD.
      defines = "#define TAP_COUNT " + std::to_string(dvr_resample_count(taps)) + "\n";
    }
    _out_w = out_w;
    _out_h = out_h;
    for (const bool layered : {false, true}) {
      if (layered) defines += "#define LAYERED\n";
      const GLuint p = _programs[layered] = gl_program(kVertex, defines.c_str(), kFragment);
      if (!p) return false;
      glUseProgram(p);
      glUniform1i(glGetUniformLocation(p, "picture"), 0);
      if (in_w != out_w) {
        glUniform1i(glGetUniformLocation(p, "taps"), 1);
        glUniform1i(glGetUniformLocation(p, "last_column"), in_w - 1);
      }
      if (layered) {
        glUniform1i(glGetUniformLocation(p, "layer"), kLayerUnit);
        glUniform1f(glGetUniformLocation(p, "across"), float(in_w) / float(out_w));
      }
      glUniform1i(glGetUniformLocation(p, "top_row"), first_row + out_h - 1);
    }
    return glGetError() == GL_NO_ERROR;
  }

  void draw(bool layered = false) const {
    glUseProgram(_programs[layered]);
    if (_taps) {
      glActiveTexture(GL_TEXTURE1);
      glBindTexture(GL_TEXTURE_2D, _taps);
      glActiveTexture(GL_TEXTURE0);  // the picture's unit, where the caller binds it
    }
    glViewport(0, 0, _out_w, _out_h);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }

  void destroy() {
    for (GLuint &p : _programs) {
      if (p) glDeleteProgram(p);
      p = 0;
    }
    if (_taps) glDeleteTextures(1, &_taps);
    _taps = 0;
  }

private:
  void upload_taps(const std::vector<DvrResampleTaps> &taps, int out_w) {
    // Three rows of RGBA32F texels a column: weights 0-3, weights 4-7, the first column (whole numbers, exact).
    std::vector<float> table(size_t(out_w) * 3 * 4);
    for (int o = 0; o < out_w; ++o) {
      for (int k = 0; k < DvrResampleTaps::kTaps; ++k) table[size_t(k / 4) * out_w * 4 + o * 4 + k % 4] = taps[o].weight[k];
      table[size_t(2) * out_w * 4 + o * 4] = static_cast<float>(taps[o].first);
    }
    glGenTextures(1, &_taps);
    glBindTexture(GL_TEXTURE_2D, _taps);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, out_w, 3);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, out_w, 3, GL_RGBA, GL_FLOAT, table.data());
    glBindTexture(GL_TEXTURE_2D, 0);
  }

  // One triangle over the whole surface.
  static constexpr const char *kVertex = R"(
void main() {
  gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0);
})";
  static constexpr const char *kFragment = R"(
precision highp float;
precision highp int;
uniform highp sampler2D picture;
uniform highp sampler2D taps;
uniform int last_column;
uniform int top_row;
out vec4 colour;
#ifdef LAYERED
uniform highp sampler2D layer;  // over the whole picture, each pixel clear (0, 0, 0, 0) or opaque
uniform float across;           // the picture's samples to one of the clip's pixels
#endif
void main() {
  ivec2 o = ivec2(gl_FragCoord.xy);
  int row = top_row - o.y;  // GL's rows count up from the bottom
#ifdef TAP_COUNT
  vec4 a = texelFetch(taps, ivec2(o.x, 0), 0);
  vec4 b = texelFetch(taps, ivec2(o.x, 1), 0);
  int first = int(texelFetch(taps, ivec2(o.x, 2), 0).x);
  float w[8] = float[8](a.x, a.y, a.z, a.w, b.x, b.y, b.z, b.w);
  vec3 sum = vec3(0.0);
  for (int k = 0; k < TAP_COUNT; ++k) sum += w[k] * texelFetch(picture, ivec2(clamp(first + k, 0, last_column), row), 0).rgb;
  vec3 c = sum;
#else
  vec3 c = texelFetch(picture, ivec2(o.x, row), 0).rgb;
#endif
#ifdef LAYERED
  vec4 l = texture(layer, vec2((float(o.x) + 0.5) * across, float(row) + 0.5) / vec2(textureSize(picture, 0)));
  c = c * (1.0 - l.a) + l.rgb;
#endif
  colour = vec4(c, 1.0);
})";

  std::array<GLuint, 2> _programs{};  // without a layer, with one
  GLuint _taps = 0;
  int _out_w = 0, _out_h = 0;
};
}  // namespace kp
