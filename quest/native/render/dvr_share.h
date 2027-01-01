// The pictures the screen has put on the GPU, for the DVR: copied on the GPU to textures the encoder's context reads
// (DvrTextures), so that a clip's pictures are not uploaded a second time.
#pragma once
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>

#include "shown_picture.h"

namespace kp {
class VideoRenderer;

// Implemented by the DVR (jni/dvr.cpp), called on the screen's thread. Its EGL context from now on (EGL_NO_CONTEXT:
// it is going away) ...
void dvr_screen_context(EGLContext context);
// ... and, after a present, the lines of pictures to copy out of the renderer's texture (ShownRows::take). Nothing
// without a clip; never waits.
void dvr_presented(VideoRenderer &renderer, const ShownCopies &copies);

// The textures the encoder's context draws a clip's pictures from: one of its own, and a few that it shares with the
// screen's context (the two are of one share group), a picture in each. The screen's context copies a picture's lines
// into its texture as they come (with low latency the next picture's first strips are in the screen's texture before
// the last of this one's: no moment has one picture whole there). The encoder's takes the texture once the picture is
// whole (take), sends the lines the screen no longer had (fill), draws from it and gives it back (release). A picture
// the screen made no whole copy of is taken as the textures' own, every line of it missing: sent whole. Fences order
// the GPU's work both ways; the screen's side only asks them and goes without a texture when none is free.
// Where the contexts run concurrently, hold the same lock around put() and take(), and pass it to release().
class DvrTextures {
public:
  struct Slot {
    GLuint texture = 0;
    uint64_t id = 0;     // the picture it holds or is taking (0: no picture)
    int next = 0;        // its lines [0, next) are settled: copied, or among the missing
    int missing_lo = 0, missing_hi = 0;  // lines the screen no longer had: the encoder sends them itself
    bool whole = false;  // every line is settled: the encoder's to read
    bool retired = false;  // no encoder completion fence: keep the texture until destroy()
    GLsync fence = nullptr;  // the last work on the texture, the screen's or the encoder's
  };

  // The encoder's context: its own texture, for pictures width x height, left bound. False: it could not be made.
  bool init(int width, int height) {
    _width = width, _height = height;
    _own.texture = make();
    _own.missing_hi = height;
    return glGetError() == GL_NO_ERROR;
  }
  // The encoder's context, after init(): the textures the screen's context copies into. False: none could be made
  // (every picture is then the encoder's own to send).
  bool share() {
    for (auto &s : _slots) s.texture = make();
    glFinish();  // the textures exist for the other context too
    if (glGetError() == GL_NO_ERROR) return true;
    for (auto &s : _slots) {
      glDeleteTextures(1, &s.texture);
      s.texture = 0;
    }
    return false;
  }

  // The screen's context: lines of a picture into the picture's texture (taken with the first of them, if one is
  // free). copy(texture, width, height, lo, hi). True: the encoder has a whole copy or can stop waiting for one.
  template <class Copy>
  bool put(const ShownLines &l, Copy &&copy) {
    if (!l.id || l.lo < 0 || l.lo >= l.hi || l.hi > _height) return false;
    // pictures come in order: lines of a later one mean no more of this one will come
    const bool left_behind = l.id > _seen && _seen > _finished;
    _seen = std::max(_seen, l.id);
    if (l.id <= _done) return left_behind;
    // ShownRows::take consumes the tail once. Even if the copy fails, wake the
    // encoder to upload the queued pixels now instead of waiting for another field.
    const bool tail = l.hi == _height;
    if (tail) _finished = l.id;
    Slot *s = nullptr;
    for (auto &x : _slots)
      if (x.id == l.id && !x.whole) s = &x;
    if (!s && !(s = free_slot(l.id))) return tail || left_behind;
    if (l.lo > s->next) {  // lines in between were not copied; one stretch is kept (a second widens it)
      if (s->missing_lo == s->missing_hi) s->missing_lo = s->next;
      s->missing_hi = l.lo;
    }
    if (!copy(s->texture, _width, _height, l.lo, l.hi)) {
      s->id = 0;
      return tail || left_behind;
    }
    s->next = l.hi;
    if (!tail) return left_behind;
    s->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();  // or the other context could wait for a fence never sent
    if (s->fence) s->whole = true;
    else s->id = 0;
    return true;
  }

  // The encoder takes a whole screen copy if available. With wait, return null only while
  // the screen could still finish it. Once the tail or a later picture has arrived, use
  // the private texture for a missing copy. An unnumbered picture always uses that texture.
  const Slot *take(uint64_t id, bool wait) {
    if (!id) return &_own;
    _done = std::max(_done, id - 1);
    const Slot *whole = nullptr;
    bool can_share = false;
    for (auto &s : _slots) {
      if (!s.texture || s.retired) continue;
      can_share = true;
      if (s.id && s.id < id) s.id = 0, s.whole = false;
      if (s.id == id && s.whole) whole = &s;
    }
    if (!whole && can_share && wait && id >= _seen && id > _finished) return nullptr;
    _done = std::max(_done, id);
    return whole ? whole : &_own;
  }
  // The encoder's context (no lock: a texture taken is its alone): the texture bound, on the active unit, with the
  // lines it lacks sent from the picture's own pixels (rgbx: its line 0 first). Whole from then on.
  void fill(const Slot *s, const uint8_t *rgbx) {
    if (s->fence) glWaitSync(s->fence, 0, GL_TIMEOUT_IGNORED);  // the GPU's wait, not this thread's
    glBindTexture(GL_TEXTURE_2D, s->texture);
    const int lines = s->missing_hi - s->missing_lo;
    if (lines)
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, s->missing_lo, _width, lines, GL_RGBA, GL_UNSIGNED_BYTE,
                      rgbx + size_t(s->missing_lo) * _width * 4);
  }
  // The encoder's context, after its draw. The slot stays whole and owned by
  // the encoder through the GL calls. Only publishing it needs the screen lock.
  void release(const Slot *slot, std::mutex &shared) {
    if (slot == &_own) return;
    Slot &s = _slots[slot - _slots.data()];
    glDeleteSync(s.fence);
    const GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!fence) {
      // A flush alone cannot prove the encoder has finished reading. Keep
      // this texture out of circulation even when later pictures advance _done.
      // draw() already checked its errors. Consume the failed fence's error
      // here so the next draw can continue on another slot or a private upload.
      (void)glGetError();
    }
    glFlush();
    std::lock_guard lock(shared);
    s.fence = fence;
    s.retired = !fence;
    s.id = 0;
    s.whole = false;
  }

  void destroy() {
    for (auto &s : _slots) {
      if (s.fence) glDeleteSync(s.fence);
      if (s.texture) glDeleteTextures(1, &s.texture);
      s = {};
    }
    if (_own.texture) glDeleteTextures(1, &_own.texture);
    _own = {};
  }

private:
  // A texture of a picture's size, read texel by texel (dvr_resample.h); it stays bound.
  GLuint make() const {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, _width, _height);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
  }

  // A texture for picture `id`: one given back, or one whose picture was left unfinished. Not one the GPU still works
  // on for the encoder.
  Slot *free_slot(uint64_t id) {
    for (auto &s : _slots) {
      if (!s.texture || s.retired || (s.id && (s.whole || s.id > id))) continue;
      if (s.fence) {
        const GLenum r = glClientWaitSync(s.fence, 0, 0);
        if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED) continue;
        glDeleteSync(s.fence);
        s.fence = nullptr;
      }
      s.id = id;
      s.next = s.missing_lo = s.missing_hi = 0;
      s.whole = false;
      return &s;
    }
    return nullptr;
  }

  int _width = 0, _height = 0;
  uint64_t _done = 0;   // the encoder asks for none up to this one
  uint64_t _seen = 0;   // the newest picture lines of which came (put)
  uint64_t _finished = 0;  // newest picture whose final lines have already been offered
  // one being filled, one whole and waiting, one the encoder draws from, and one to spare
  std::array<Slot, 4> _slots{};
  Slot _own;            // the encoder's own, every line of it missing: a picture the screen made no whole copy of
};
}  // namespace kp
