// A bounded exchange of GLES textures between the preview and the encoder. Both ES3 contexts
// must be in the same share group. The caller serializes slot metadata. GPU work is ordered by
// fences in both directions; the preview only polls and skips a busy slot.
#pragma once
#include <GLES3/gl3.h>
#include <array>
#include "dvr_preview.h"
#include "video_renderer.h"

namespace kp {
class DvrTextures {
public:
  struct Slot {
    GLuint texture = 0;
    DvrPreviewPicture picture{};
    GLsync fence = nullptr;
  };

  // Encoder context. Storage is allocated once, before these texture names are published.
  bool init(int width, int height) {
    _width = width;
    _height = height;
    for (auto &s : _slots) {
      glGenTextures(1, &s.texture);
      glBindTexture(GL_TEXTURE_2D, s.texture);
      glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);  // read sample by sample (dvr_resample.h)
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glFinish();
    return glGetError() == GL_NO_ERROR;
  }

  // Preview context, after the live swap. A slow recorder or GPU never inserts a wait on this thread.
  // True: the picture is in a slot, for find().
  bool capture(VideoRenderer &renderer, DvrPreviewPicture picture) {
    if (!picture.id || picture.id <= _consumed) return false;
    for (auto &s : _slots) {
      if (s.picture.id || !s.texture) continue;
      if (s.fence) {
        const auto status = glClientWaitSync(s.fence, 0, 0);
        if (status != GL_ALREADY_SIGNALED && status != GL_CONDITION_SATISFIED) continue;
        glDeleteSync(s.fence);
        s.fence = nullptr;
      }
      if (!renderer.copy_picture_rows(s.texture, _width, _height, picture.overwritten)) return false;
      s.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
      if (s.fence) s.picture = picture;
      else s.picture.id = UINT64_MAX;  // cannot prove completion: quarantine until teardown
      glFlush();
      return s.fence != nullptr;
    }
    return false;
  }

  // Encoder context. Discard snapshots for pictures which never entered the CPU queue. Their
  // producer fences stay with the slots until the preview can safely overwrite them.
  Slot *find(uint64_t id) {
    for (auto &s : _slots) {
      if (s.picture.id && s.picture.id < id) s.picture = {};
      if (id && s.picture.id == id) return &s;
    }
    return nullptr;
  }

  // Encoder context with its read FBO bound. Rebind after the producer fence so the encoder
  // observes the other context's writes. Repair the newer field's top rows from the retained
  // decoder allocation, or upload the whole field to the private texture when the preview missed it.
  static int bind_picture(const Slot *slot, GLuint fallback, const uint8_t *pixels, int width, int height) {
    const int rows = slot ? slot->picture.overwritten : height;
    if (slot) glWaitSync(slot->fence, 0, GL_TIMEOUT_IGNORED);
    const GLuint source = slot ? slot->texture : fallback;
    glBindTexture(GL_TEXTURE_2D, source);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source, 0);
    if (rows) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, rows, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    return rows;
  }

  void consume(uint64_t id) { _consumed = std::max(_consumed, id); }

  // Called with the encoder context current, after its read. The preview may reuse the texture
  // only after this fence signals, including when a clipped top strip was patched on this context.
  void release(Slot &s) {
    glDeleteSync(s.fence);
    s.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    s.picture = s.fence ? DvrPreviewPicture{} : DvrPreviewPicture{UINT64_MAX, 0};
    glFlush();
  }

  void destroy() {
    for (auto &s : _slots) {
      if (s.fence) glDeleteSync(s.fence);
      if (s.texture) glDeleteTextures(1, &s.texture);
      s = {};
    }
    _consumed = 0;
  }

private:
  int _width = 0, _height = 0;
  uint64_t _consumed = 0;
  std::array<Slot, 3> _slots{};
};
}  // namespace kp
