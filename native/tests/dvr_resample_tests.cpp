// The DVR's square-pixel resize (dvr_resample.h) on an actual ES3 context: every raster the app records, drawn by
// the shader from a 720-wide picture, against Lanczos-3 worked out here on its own in double precision.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>
#include "dvr_resample.h"

namespace {
constexpr int kIn = 720;
constexpr double kPi = 3.14159265358979323846;

double lanczos3(double x) {
  if (std::abs(x) < 1e-12) return 1;
  if (std::abs(x) >= 3) return 0;
  return std::sin(kPi * x) / (kPi * x) * std::sin(kPi * x / 3) / (kPi * x / 3);
}

// Output column o's weights over input columns (edges clamped, so repeats add up), from the definition.
std::vector<double> reference_row(int out_w, int o) {
  const double scale = double(kIn) / out_w, stretch = std::max(scale, 1.0);
  const double centre = (o + 0.5) * scale - 0.5;
  std::vector<double> w(kIn, 0.0);
  double sum = 0;
  for (int i = int(std::floor(centre - 3 * stretch)); i <= int(std::ceil(centre + 3 * stretch)); ++i) {
    const double v = lanczos3((i - centre) / stretch);
    w[std::clamp(i, 0, kIn - 1)] += v;
    sum += v;
  }
  for (auto &v : w) v /= sum;
  return w;
}

int fail(const char *what) {
  std::fprintf(stderr, "dvr_resample: %s\n", what);
  return 1;
}
}  // namespace

int main() {
  // The taps: as the definition, and refused where the kernel would not fit in kTaps.
  for (int out_w : {640, 646, 768, 860, 864, 1024}) {
    const auto taps = kp::dvr_resample_taps(kIn, out_w);
    if (int(taps.size()) != out_w) return fail("taps missing");
    for (int o = 0; o < out_w; ++o) {
      const auto ref = reference_row(out_w, o);
      std::vector<double> got(kIn, 0.0);
      for (int k = 0; k < kp::DvrResampleTaps::kTaps; ++k) got[std::clamp(taps[o].first + k, 0, kIn - 1)] += taps[o].weight[k];
      for (int i = 0; i < kIn; ++i)
        if (std::abs(got[i] - ref[i]) > 1e-6) return fail("a weight differs from the definition");
    }
  }
  if (!kp::dvr_resample_taps(kIn, 539).empty() || !kp::dvr_resample_taps(kIn, 2881).empty() ||
      kp::dvr_resample_taps(kIn, 540).empty())
    return fail("the range of widths it takes");

  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, nullptr, nullptr)) return 77;
  const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                          EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
  EGLConfig config;
  EGLint count;
  if (!eglChooseConfig(d, attrs, &config, 1, &count) || !count) return 77;
  const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  const EGLint size[] = {EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
  EGLSurface surface = eglCreatePbufferSurface(d, config, size);
  EGLContext context = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
  if (surface == EGL_NO_SURFACE || context == EGL_NO_CONTEXT || !eglMakeCurrent(d, surface, surface, context)) return 77;

  struct Case { int in_h, out_w, out_h; };
  for (const Case c : {Case{484, 646, 484}, Case{484, 640, 480}, Case{484, 860, 484}, Case{484, 864, 480},
                       Case{576, 768, 576}, Case{576, 1024, 576}}) {
    // Noise with hard edges in it: OSD-like runs of full white and black every few lines.
    std::vector<uint8_t> picture(size_t(kIn) * c.in_h * 4);
    uint32_t seed = 12345u + c.out_w;
    for (int y = 0; y < c.in_h; ++y)
      for (int x = 0; x < kIn; ++x)
        for (int ch = 0; ch < 4; ++ch) {
          seed = seed * 1664525u + 1013904223u;
          uint8_t v = uint8_t(seed >> 24);
          if (y % 7 == 3) v = (x / 5) % 2 ? 255 : 0;
          picture[(size_t(y) * kIn + x) * 4 + ch] = v;
        }
    GLuint source, target, fbo;
    glGenTextures(1, &source);
    glBindTexture(GL_TEXTURE_2D, source);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, kIn, c.in_h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kIn, c.in_h, GL_RGBA, GL_UNSIGNED_BYTE, picture.data());
    glGenTextures(1, &target);
    glBindTexture(GL_TEXTURE_2D, target);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, c.out_w, c.out_h);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return fail("framebuffer");

    const int first_row = (c.in_h - c.out_h) / 2;
    kp::DvrResample resample;
    if (!resample.init(kIn, first_row, c.out_w, c.out_h)) return fail("init");
    glBindTexture(GL_TEXTURE_2D, source);
    resample.draw();
    std::vector<uint8_t> out(size_t(c.out_w) * c.out_h * 4);
    glReadPixels(0, 0, c.out_w, c.out_h, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    if (glGetError() != GL_NO_ERROR) return fail("GL error");

    int worst = 0;
    long off_by_one = 0;
    for (int x = 0; x < c.out_w; ++x) {
      const auto row_weights = reference_row(c.out_w, x);
      std::vector<std::pair<int, double>> w;
      for (int i = 0; i < kIn; ++i)
        if (row_weights[i] != 0) w.emplace_back(i, row_weights[i]);
      for (int y = 0; y < c.out_h; ++y) {
        const int row = first_row + c.out_h - 1 - y;  // read back bottom row first; the clip's top is the picture's
        for (int ch = 0; ch < 3; ++ch) {
          double v = 0;
          for (const auto &[i, weight] : w) v += weight * picture[(size_t(row) * kIn + i) * 4 + ch];
          const int want = int(std::lround(std::clamp(v, 0.0, 255.0)));
          const int diff = std::abs(int(out[(size_t(y) * c.out_w + x) * 4 + ch]) - want);
          worst = std::max(worst, diff);
          off_by_one += diff == 1;
        }
      }
    }
    std::printf("%dx%d from 720x%d (rows %d-%d): worst difference %d, %ld samples off by one\n", c.out_w, c.out_h,
                c.in_h, first_row, first_row + c.out_h - 1, worst, off_by_one);
    if (worst > 1) return fail("the shader's picture differs from Lanczos-3");
    resample.destroy();
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &target);
    glDeleteTextures(1, &source);
  }
  std::printf("dvr_resample: ok\n");
  return 0;
}
