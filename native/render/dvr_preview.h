// Which rows of a completed analog picture survive in the preview's next texture upload.
#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#ifdef __ANDROID__
#include <EGL/egl.h>
#endif

namespace kp {
struct DvrPreviewPicture {
  uint64_t id = 0;
  int overwritten = 0;  // rows [0, overwritten) now belong to a newer field
};

#ifdef __ANDROID__
class VideoRenderer;
void dvr_preview_context(EGLContext context);
void dvr_presented(VideoRenderer &renderer, DvrPreviewPicture picture);
#endif

class DvrPreviewRows {
public:
  uint64_t post(int lo, int hi, int height) {
    if (lo == 0) _next = 0;
    if (lo != _next) {
      clear();  // a hidden strip makes the contents of the texture ambiguous
      return 0;
    }
    _next = hi;
    if (hi == height) {
      _next = -1;
      _pending = {++_serial, 0};
      return _pending.id;
    }
    _pending.overwritten = std::max(_pending.overwritten, hi);
    return 0;
  }
  DvrPreviewPicture take() { return std::exchange(_pending, {}); }
  void clear() { _pending = {}; _next = -1; }

private:
  int _next = -1;
  uint64_t _serial = 0;  // survives clears and retunes so a delayed present can never match a new clip
  DvrPreviewPicture _pending;
};
}  // namespace kp
