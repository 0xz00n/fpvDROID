// Decoder to render thread (screen.h). Screen serializes posts and transfers, then uploads with the lock released.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "latency.h"
#include "shown_picture.h"
#include "video.h"

namespace kp {

// Steady-clock seconds of the newest and oldest covered row arrivals. Missing rows expire independently.
struct PictureAge {
  static constexpr double stall = .100;
  double last = 0, coverage = 0;
  int missing = 0;
};

// Rows [lo, hi) of a picture.
struct Rows {
  int lo = 0, hi = 0;
  bool empty() const { return lo >= hi; }
};

// The rows that changed since a look, as at most two stretches that do not touch. With strips a render thread that is
// one strip behind finds the end of one picture and the start of the next: two strips. As one stretch, from the first
// row to the last, that was the whole picture sent to the GPU and drawn again, and it took so long that the next look
// found several strips as well: so went, while recording, 27 to 32 % of a Pixel 8 Pro's HDZero pictures and 72 % of
// an LG G7's with both antennas (2026-12-16). MEASURED on the G7's GPU, 720p60 off screen (2026-12-23): such a look
// 9.6 ms on a fast core and 18 on a slow one, the two strips alone 3.5 and 4.0.
struct ChangedRows {
  std::array<Rows, 2> part{};  // empty ones are not in use

  // Rows r changed too. The rows that count as changed by it: r, or all h of the picture where r would be a third
  // stretch (rows were left out between: with the Hide off HDZero passes over a strip that is mostly noise).
  Rows add(Rows r, int h) {
    const Rows came = r;
    for (Rows &p : part) {
      if (p.empty() || r.lo > p.hi || p.lo > r.hi) continue;
      r = {std::min(r.lo, p.lo), std::max(r.hi, p.hi)};
      p = {};
    }
    for (Rows &p : part)
      if (p.empty()) {
        p = r;
        return came;
      }
    part = {Rows{0, h}, Rows{}};
    return part[0];
  }
  bool any() const { return !part[0].empty() || !part[1].empty(); }
  bool all(int h) const {
    return std::any_of(part.begin(), part.end(), [h](const Rows &p) { return p.lo == 0 && p.hi == h; });
  }
};

// What came between two looks of the render thread.
struct NewRows {
  ChangedRows rows;     // none: nothing came
  NewLines lines;       // ... and when what is in them was taken, each frame a part (latency.h)
  double posted_t = 0;  // when the first of it was handed over
  double newest_t = 0;  // most recent receiver timestamp among the new rows
  bool whole = false;   // at least one whole picture, so bypass the strip gate
  bool single_field = false;  // exactly one whole callback, eligible for field pacing
  bool resumed = false; // the first batch after a break in reception
};

// The render thread's side. With take_for_upload only the changed rows are guaranteed current.
struct TakenPicture {
  std::vector<uint8_t> rgbx;  // renderer-owned copy of the decoder's borrowed pixels
  int width = 0, height = 0;
  NewRows came;
  PictureAge age;
  ShownCopies copies;  // which of the lines in the texture after this are the DVR's to copy now
  std::shared_ptr<const PictureLayer> layer;  // what lies over the picture (Frame::layer)
};

// The decode thread's side, and the step across. The caller holds one lock around each call. Frames' rows are written
// here, and the render thread's look takes them over into a picture of its own, to work on with the lock let go. A row
// in here is good from the frame that brings it to the look that takes it, no longer.
class PictureHandover {
public:
  // Mark the first returning strip for immediate presentation, even after a short USB reopen.
  void interrupt() { _interrupted = true; }

  // A frame's new rows (all of them, or a strip's: Frame::y0, y1). now: the steady clock, s. When they finish a
  // picture, its number (ShownRows: the DVR finds the copy made of it on the GPU by that); else 0.
  uint64_t post(const Frame &f, double now) {
    const bool resume = _interrupted || (_last > 0 && now - _last >= PictureAge::stall);
    const size_t bytes = static_cast<size_t>(f.width) * f.height * 4;
    // Both a new raster and a resumed stream start black until their rows arrive.
    const bool reset = resume || f.width != _w || f.height != _h;
    if (reset) {
      clear();
      _w = f.width;
      _h = f.height;
      _rgbx.assign(bytes, 0);
      _stamps.reserve(_h);
      _stamps.assign(1, Stamp{0, _h, false});
    }
    if (_came.posted_t <= 0) _came.posted_t = now;
    // Untimed callbacks also count. Never pace a merged batch using a
    // timestamp from an earlier field or from only part of the picture.
    const bool top = f.y0 == 0, bottom = f.finished();
    _came.single_field = !_came.rows.any() && top && bottom;
    if (reset) _came.rows.add({0, _h}, _h);
    const Rows r = _came.rows.add({f.y0, f.y1}, _h);
    // A third separate range forces a full texture upload. The decoder's
    // history outside this strip can predate a dropout, so never import it.
    _expanded |= r.lo != f.y0 || r.hi != f.y1;
    f.copy_rows(_rgbx.data(), f.y0, f.y1);
    if (top && bottom) _came.whole = true;
    if (const auto [first, last] = f.times; last > 0) {
      // Append directly. A temporary NewLines would allocate for every strip under the decoder lock.
      auto &lines = _came.lines;
      _came.newest_t = std::max(_came.newest_t, last);
      if (top && first > 0) lines.top_t = first;
      if (bottom) lines.bottom_t = last;
      if (lines.parts.size() < NewLines::max_parts) lines.parts.push_back(first);
    }
    _layer = f.layer;
    const auto id = _shown.post(f.y0, f.y1, f.height);
    _came.resumed |= resume;
    _last = now;
    stamp(f.y0, f.y1, now);
    return id;
  }

  // What came since the last look.
  const NewRows &came() const { return _came; }

  // Use the same TakenPicture throughout. Full reads also restore a texture after context loss.
  void take(TakenPicture &t) {
    transfer(t, false);
    // A replacement surface needs all rows even if no new picture arrived.
    if (!_owner.empty()) restore(t);
  }

  // A persistent GPU texture already contains everything outside the changed rows.
  // Exchange the two buffers under the decoder lock and upload from the detached one.
  // The decoder can start writing the next batch immediately, even during a slow GL call.
  void take_for_upload(TakenPicture &t) { transfer(t, true); }

  // One NTSC strip can arrive during GL upload. Pick it up only when the
  // midpoint is due (last updated two successful strip submissions ago). Never replace a pending
  // DVR copy or infer new rows from an old picture after interruption.
  Rows take_due_strip(TakenPicture &t, const ChangedRows &previous, const ChangedRows &older) {
    const Rows r = _came.rows.part[0];
    if (_w != 720 || _h != 484 || t.width != _w || t.height != _h ||
        r.empty() || !_came.rows.part[1].empty() || _came.lines.parts.size() != 1 ||
        _came.whole || _came.resumed || _interrupted || _owner.empty() || _expanded ||
        _layer || t.layer || t.came.whole || t.came.resumed || t.age.missing ||
        _last < t.age.last || _last - t.age.coverage >= PictureAge::stall / 2) return {};
    const bool first = r.lo == 0, last = r.hi == _h;
    // Smooth Lines can move the upper field's strip grid by one output row.
    constexpr int height = 2 * kStripRows;
    const int tail = (_h / height) * height;
    if (last ? (r.lo != tail && r.lo != tail + 1) :
        (r.hi - r.lo != height && !(first && r.hi == height + 1))) return {};
    const int mid = (r.lo + r.hi) / 2;
    auto includes = [mid](const ChangedRows &rows) {
      for (const auto &p : rows.part) if (p.lo <= mid && mid < p.hi) return true;
      return false;
    };
    if (includes(previous) || !includes(older)) return {};
    bool adjacent = false;
    for (const auto &p : t.came.rows.part) {
      if (p.lo < r.hi && p.hi > r.lo) return {};
      if (p.hi == (first ? _h : r.lo)) adjacent = true;
    }
    if (!adjacent || (first && !t.came.rows.part[1].empty())) return {};
    for (int i = 0; i < t.copies.count; ++i) {
      const auto &c = t.copies.lines[i];
      if (c.lo < r.hi && c.hi > r.lo) return {};
    }
    auto shown = _shown;
    const auto copies = shown.take();
    if (last) {
      if (copies.count != 1 || copies.lines[0].hi != _h) return {};
      const auto &tail = copies.lines[0];
      const int n = t.copies.count;
      if (n && t.copies.lines[n - 1].id == tail.id) {
        if (t.copies.lines[n - 1].hi != tail.lo) return {};
        t.copies.lines[n - 1].hi = _h;
      } else {
        if (n >= 2) return {};
        t.copies.lines[t.copies.count++] = tail;
      }
    } else if (copies.count) return {};
    _shown = shown;
    const size_t stride = size_t(_w) * 4;
    std::copy_n(_rgbx.data() + stride * r.lo, stride * (r.hi - r.lo), t.rgbx.data() + stride * r.lo);
    std::fill(_owner.begin() + r.lo, _owner.begin() + r.hi, _front);
    t.came.rows.add(r, _h);
    t.came.lines.add(_came.lines);
    t.came.newest_t = std::max(t.came.newest_t, _came.newest_t);
    _came.lines.parts.clear();
    auto reuse = std::move(_came.lines.parts);
    _came = {};
    _came.lines.parts = std::move(reuse);
    coverage(t);
    return r;
  }

  void clear() {
    _came = {};
    _w = _h = 0;
    _owner.clear();
    _interrupted = false;
    _expanded = false;
    _last = 0;
    _shown.clear();
    _layer.reset();
  }

private:
  // Sorted runs cover [0,height). Usually only 8 runs for an analog field.
  // Split at strip boundaries so a sparse or overlapping update cannot refresh
  // an untouched row. Storage is reserved once when the raster changes.
  struct Stamp { double arrival; int end; bool pending; };
  void stamp(int lo, int hi, double now) {
    auto first = _stamps.begin();
    while (first->end <= lo) ++first;
    if (lo > (first == _stamps.begin() ? 0 : (first-1)->end)) {
      Stamp prefix = *first;
      prefix.end = lo;
      first = _stamps.insert(first, prefix) + 1;
    }
    auto stop = first;
    while (stop != _stamps.end() && stop->end <= hi) ++stop;
    const Stamp next{now, hi, true};
    if (first == stop) _stamps.insert(first, next);
    else {
      *first = next;
      _stamps.erase(first + 1, stop);
    }
  }
  void combine(TakenPicture &t) {
    if (_owner.empty()) _owner.assign(_h, _front);
    int lo = 0;
    for (const auto &run : _stamps) {
      if (run.pending) std::fill(_owner.begin()+lo, _owner.begin()+run.end, _front ^ 1);
      lo = run.end;
    }
    restore(t);
    _expanded = false;
  }
  void coverage(TakenPicture &t) {
    PictureAge age{_last, _last};
    bool expired = false;
    int lo = 0;
    for (auto &run : _stamps) {
      run.pending = false;
      if (run.arrival && _last - run.arrival >= PictureAge::stall) {
        run.arrival = 0;
        expired = true;
      }
      if (!run.arrival) age.missing += run.end - lo;
      else age.coverage = std::min(age.coverage, run.arrival);
      lo = run.end;
    }
    // Usually the texture is complete and no pixels need touching. If rows
    // age out during a partial stream, blank them in BOTH the texture and the
    // CPU picture used to reconstruct a replacement surface. A third disjoint
    // range may also have expanded to a whole upload containing retained rows.
    if (expired || (age.missing && t.came.rows.all(_h))) {
      if (!_owner.empty()) restore(t);
      const size_t stride = static_cast<size_t>(_w) * 4;
      lo = 0;
      for (const auto &run : _stamps) {
        if (!run.arrival) std::fill_n(t.rgbx.data() + lo * stride, (run.end - lo) * stride, 0);
        lo = run.end;
      }
      t.came.rows.part = {Rows{0,_h}, Rows{}};
    }
    t.age = age;
  }

  void transfer(TakenPicture &t, bool upload_only) {
    t.layer = _layer;
    t.copies = {};
    // Recycle the previous batch's storage for the decoder, even on an empty look.
    auto reusable = std::move(t.came.lines.parts);
    reusable.clear();
    t.came = std::exchange(_came, {});
    _came.lines.parts = std::move(reusable);
    if (!t.came.rows.any()) {
      if (!_h) t.age = {};
      return;
    }
    t.width = _w;
    t.height = _h;
    t.rgbx.resize(_rgbx.size());  // (it had another size only where every row of this one is new)
    if (_expanded) {
      combine(t);
    } else if (t.came.rows.all(_h)) {
      t.rgbx.swap(_rgbx);
      _owner.clear();
    } else if (upload_only || !_owner.empty()) {
      if (_owner.empty()) _owner.assign(_h, _front);
      t.rgbx.swap(_rgbx);
      _front ^= 1;
      for (const Rows &r : t.came.rows.part)
        std::fill(_owner.begin() + r.lo, _owner.begin() + r.hi, _front);
    } else {
      const size_t stride = static_cast<size_t>(_w) * 4;
      for (const Rows &r : t.came.rows.part)
        std::copy_n(_rgbx.data() + r.lo * stride, (r.hi - r.lo) * stride, t.rgbx.data() + r.lo * stride);
    }
    t.copies = _shown.take();
    coverage(t);
  }

  void restore(TakenPicture &t) {
    // Include the incoming rows before choosing a destination. Copy at most half a picture.
    if (std::count(_owner.begin(), _owner.end(), _front) < (_h + 1) / 2) {
      t.rgbx.swap(_rgbx);
      _front ^= 1;
    }
    const size_t stride = static_cast<size_t>(_w) * 4;
    for (int y = 0; y < _h;) {
      if (_owner[y] == _front) { ++y; continue; }
      const int lo = y++;
      while (y < _h && _owner[y] != _front) ++y;
      std::copy_n(_rgbx.data() + lo * stride, (y - lo) * stride, t.rgbx.data() + lo * stride);
    }
    _owner.clear();
  }

  // While doing partial uploads each row's newest copy lives in one of the two buffers.
  // Empty means all rows are current in t. Strip pickup, expiry and full reads use this map.
  uint8_t _front = 0;
  bool _interrupted = false, _expanded = false;
  double _last = 0;
  std::vector<Stamp> _stamps;
  std::vector<uint8_t> _owner;
  std::vector<uint8_t> _rgbx;
  int _w = 0, _h = 0;
  NewRows _came;
  ShownRows _shown;  // whose lines they are, picture by picture
  std::shared_ptr<const PictureLayer> _layer;
};

}  // namespace kp
