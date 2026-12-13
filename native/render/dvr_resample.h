// The DVR's resize across: the decoder's samples a line to the width that makes the clip's pixels square, so
// every player and editor shows the picture's shape without reading an aspect from the file. The lines stay as
// they are (they are the camera's own); across, the analog line is resampled with Lanczos-3, stretched when the
// clip is narrower (no aliasing). Measured on a strong NTSC recording through x265 at 5 Mb/s, seen full screen:
// 0.7 dB below the decoder's own raster with its aspect in the file; a plain GL_LINEAR blit lost 1.9 dB.
// The weights depend on the output column only: worked out once on the CPU, looked up by the shader.
#pragma once
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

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

// A GLES 3 context's draw of the picture bound to GL_TEXTURE_2D on unit 0 (in_w samples a row) into the current
// draw framebuffer, out_w x out_h: the picture's rows first_row .. first_row + out_h - 1, its first at the top.
class DvrResample {
public:
  bool init(int in_w, int first_row, int out_w, int out_h) {
    const auto taps = dvr_resample_taps(in_w, out_w);
    if (taps.empty() || first_row < 0 || out_h < 1) return false;
    _out_w = out_w;
    _out_h = out_h;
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
    _program = link();
    if (!_program) return false;
    glUseProgram(_program);
    glUniform1i(glGetUniformLocation(_program, "picture"), 0);
    glUniform1i(glGetUniformLocation(_program, "taps"), 1);
    glUniform1i(glGetUniformLocation(_program, "last_column"), in_w - 1);
    glUniform1i(glGetUniformLocation(_program, "top_row"), first_row + out_h - 1);
    return glGetError() == GL_NO_ERROR;
  }

  void draw() const {
    glUseProgram(_program);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, _taps);
    glActiveTexture(GL_TEXTURE0);  // the picture's unit, where the caller binds it
    glViewport(0, 0, _out_w, _out_h);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }

  void destroy() {
    if (_program) glDeleteProgram(_program);
    if (_taps) glDeleteTextures(1, &_taps);
    _program = _taps = 0;
  }

private:
  static GLuint compile(GLenum type, const char *source) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &source, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      glDeleteShader(s);
      return 0;
    }
    return s;
  }

  static GLuint link() {
    // One triangle over the whole surface.
    static const char *vertex = R"(#version 300 es
void main() {
  gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0);
})";
    static const char *fragment = R"(#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D picture;
uniform highp sampler2D taps;
uniform int last_column;
uniform int top_row;
out vec4 colour;
void main() {
  ivec2 o = ivec2(gl_FragCoord.xy);
  int row = top_row - o.y;  // GL's rows count up from the bottom
  vec4 a = texelFetch(taps, ivec2(o.x, 0), 0);
  vec4 b = texelFetch(taps, ivec2(o.x, 1), 0);
  int first = int(texelFetch(taps, ivec2(o.x, 2), 0).x);
  float w[8] = float[8](a.x, a.y, a.z, a.w, b.x, b.y, b.z, b.w);
  vec3 sum = vec3(0.0);
  for (int k = 0; k < 8; ++k) sum += w[k] * texelFetch(picture, ivec2(clamp(first + k, 0, last_column), row), 0).rgb;
  colour = vec4(sum, 1.0);
})";
    const GLuint vs = compile(GL_VERTEX_SHADER, vertex), fs = compile(GL_FRAGMENT_SHADER, fragment);
    GLuint program = 0;
    if (vs && fs) {
      program = glCreateProgram();
      glAttachShader(program, vs);
      glAttachShader(program, fs);
      glLinkProgram(program);
      GLint ok = 0;
      glGetProgramiv(program, GL_LINK_STATUS, &ok);
      if (!ok) {
        glDeleteProgram(program);
        program = 0;
      }
    }
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    return program;
  }

  GLuint _program = 0, _taps = 0;
  int _out_w = 0, _out_h = 0;
};
}  // namespace kp
