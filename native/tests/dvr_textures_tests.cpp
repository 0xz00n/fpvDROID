// Two actual ES3 share-group contexts. Check the bytes sent to the encoder, including a
// preview presentation that already contains the beginning of the next field.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <array>
#include <cstdio>
#include "dvr_textures.h"

int main() {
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
  EGLContext preview = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
  EGLContext encoder = eglCreateContext(d, config, preview, version);
  if (surface == EGL_NO_SURFACE || preview == EGL_NO_CONTEXT || encoder == EGL_NO_CONTEXT) return 77;
  auto current = [&](EGLContext context) { return eglMakeCurrent(d, surface, surface, context) == EGL_TRUE; };
  kp::VideoRenderer renderer;
  kp::DvrTextures textures;
  if (!current(preview) || !renderer.init() || !current(encoder) || !textures.init(4, 4)) return 1;
  GLuint fbo, fallback;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glGenTextures(1, &fallback);
  glBindTexture(GL_TEXTURE_2D, fallback);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);

  // Include full reuse, partially overwritten fields, and a presentation that never arrived.
  for (int i = 0; i < 16; ++i) {
    const int top = i % 4;
    const bool missed = i % 5 == 4;
    const uint64_t id = i + 1;
    std::array<uint8_t, 64> original{}, result{};
    for (size_t k = 0; k < original.size(); ++k) original[k] = static_cast<uint8_t>(i * 7 + k);
    auto shown = original;
    std::fill_n(shown.begin(), top * 16, 0xee);
    if (!current(preview)) return 1;
    renderer.upload(shown.data(), 4, 4);
    if (!missed) textures.capture(renderer, {id, top});
    if (!current(encoder)) return 1;
    auto *slot = textures.find(id);
    if ((slot != nullptr) == missed) return 1;
    const int rows = textures.bind_picture(slot, fallback, original.data(), 4, 4);
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, result.data());
    if (result != original || rows != (missed ? 4 : top) || glGetError() != GL_NO_ERROR) return 1;
    textures.consume(id);
    if (slot) textures.release(*slot);
    glFinish();  // deterministic slot reuse on software renderers
  }
  // Fill all three slots without returning any of them. A fourth present skips capture
  // while the live texture advances; the encoder still reads the oldest field intact.
  if (!current(preview)) return 1;
  for (uint64_t id = 20; id <= 23; ++id) {
    std::array<uint8_t, 64> pixels;
    pixels.fill(static_cast<uint8_t>(id));
    renderer.upload(pixels.data(), 4, 4);
    textures.capture(renderer, {id, 0});
  }
  if (!current(encoder)) return 1;
  for (uint64_t id = 20; id <= 22; ++id) {
    auto *held = textures.find(id);
    if (!held || textures.bind_picture(held, fallback, nullptr, 4, 4) != 0) return 1;
    std::array<uint8_t, 64> bytes;
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, bytes.data());
    if (!std::all_of(bytes.begin(), bytes.end(), [id](uint8_t pixel) { return pixel == id; })) return 1;
    textures.consume(id);
    textures.release(*held);
  }
  if (textures.find(23) || glGetError() != GL_NO_ERROR) return 1;
  textures.destroy();
  glDeleteTextures(1, &fallback);
  glDeleteFramebuffers(1, &fbo);
  if (!current(preview)) return 1;
  renderer.destroy();
  eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroyContext(d, encoder);
  eglDestroyContext(d, preview);
  eglDestroySurface(d, surface);
  eglTerminate(d);
  std::puts("Shared-context full, partial, missed and backpressured pictures matched byte for byte");
}
