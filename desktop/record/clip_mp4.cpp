// fpvDROID desktop: what the DVR reads in an MP4 and writes into one: a clip's length, and for a clip that was written
// in fragments the index that makes an ordinary MP4 of it. See clip_file.h.
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstring>
#include <string_view>
#include <vector>

#include "clip_file.h"
#include "mp4_box.h"

namespace kp::desk {
namespace fs = std::filesystem;
namespace {

// A file read and written at places. (The C++ library's streams neither cut a file short nor say when it is on the
// disk, and on Windows they keep nobody else out.)
class File {
public:
  // change: to write into it as well, which only one may at a time; others may read it meanwhile.
  File(const fs::path &p, bool change) {
#ifdef _WIN32
    _h = CreateFileW(p.c_str(), GENERIC_READ | (change ? GENERIC_WRITE : 0),
                     change ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    _busy = _h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION;
    LARGE_INTEGER n{};
    if (ok() && GetFileSizeEx(_h, &n)) _size = static_cast<uint64_t>(n.QuadPart);
    else _failed = true;
#else
#ifdef __linux__
    if (change && (_busy = being_written(p))) return;
#endif
    _fd = ::open(p.c_str(), (change ? O_RDWR : O_RDONLY) | O_CLOEXEC);
    struct stat s;
    if (ok() && ::fstat(_fd, &s) == 0) _size = static_cast<uint64_t>(s.st_size);
    else _failed = true;
#endif
  }
  ~File() {
#ifdef _WIN32
    if (ok()) CloseHandle(_h);
#else
    if (ok()) ::close(_fd);
#endif
  }
  File(const File &) = delete;
  File &operator=(const File &) = delete;

#ifdef _WIN32
  bool ok() const { return _h != INVALID_HANDLE_VALUE; }
#else
  bool ok() const { return _fd >= 0; }
#endif
  bool busy() const { return _busy; }  // another program is writing it, or lets nobody else
  bool failed() const { return _failed; }  // something that is in it could not be read: it does not end there
  uint64_t size() const { return _size; }

  // Small reads come from the few thousand bytes around the last one: a fragment's header, and the beginning of the
  // box after it, are one look at the disk.
  bool read(uint64_t at, void *to, size_t n) {
    if (at > _size || n > _size - at) return false;
    if (n > kNear) {
      if (read_at(at, to, n) == n) return true;
      _failed = true;
      return false;
    }
    if (at < _near_at || at + n > _near_at + _near.size()) {
      _near.resize(kNear);
      _near_at = at;
      _near.resize(read_at(at, _near.data(), static_cast<size_t>(std::min<uint64_t>(kNear, _size - at))));
      if (_near.size() < n) {
        _failed = true;
        return false;
      }
    }
    std::memcpy(to, _near.data() + (at - _near_at), n);
    return true;
  }
  bool write(uint64_t at, const void *from, size_t n) {
    _near.clear();
    const auto *p = static_cast<const uint8_t *>(from);
    while (n > 0) {
      const size_t part = std::min<size_t>(n, 1 << 24);
#ifdef _WIN32
      OVERLAPPED where{};
      where.Offset = static_cast<DWORD>(at), where.OffsetHigh = static_cast<DWORD>(at >> 32);
      DWORD did = 0;
      if (!WriteFile(_h, p, static_cast<DWORD>(part), &did, &where) || did == 0) return false;
#else
      const ssize_t did = ::pwrite(_fd, p, part, static_cast<off_t>(at));
      if (did <= 0) return false;
#endif
      p += did, n -= static_cast<size_t>(did), at += static_cast<uint64_t>(did);
      _size = std::max(_size, at);
    }
    return true;
  }
  bool end_at(uint64_t size) {
    _near.clear();
#ifdef _WIN32
    LARGE_INTEGER to;
    to.QuadPart = static_cast<LONGLONG>(size);
    if (!SetFilePointerEx(_h, to, nullptr, FILE_BEGIN) || !SetEndOfFile(_h)) return false;
#else
    if (::ftruncate(_fd, static_cast<off_t>(size)) != 0) return false;
#endif
    _size = size;
    return true;
  }
  // Only what is on the disk is there after a power cut.
  bool on_disk() {
#ifdef _WIN32
    return FlushFileBuffers(_h) != 0;
#else
    return ::fsync(_fd) == 0;
#endif
  }

private:
#ifdef __linux__
  // Linux lets two programs write one file, and an ffmpeg may still be at a clip whose app has crashed. But it gives a
  // lease to read only while nobody has the file open to write (nor on a disk of the network's: there it is not known).
  static bool being_written(const fs::path &p) {
    const int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ::fcntl(fd, F_SETSIG, SIGURG);  // (sent if somebody opens it just then: by itself it is a signal that ends the app)
    const bool leased = ::fcntl(fd, F_SETLEASE, F_RDLCK) == 0, busy = !leased && errno == EAGAIN;
    if (leased) ::fcntl(fd, F_SETLEASE, F_UNLCK);
    ::close(fd);
    return busy;
  }
#endif

  static constexpr size_t kNear = 4096;
  size_t read_at(uint64_t at, void *to, size_t n) {
    auto *p = static_cast<uint8_t *>(to);
    size_t had = 0;
    while (had < n) {
#ifdef _WIN32
      OVERLAPPED where{};
      where.Offset = static_cast<DWORD>(at + had), where.OffsetHigh = static_cast<DWORD>((at + had) >> 32);
      DWORD did = 0;
      if (!ReadFile(_h, p + had, static_cast<DWORD>(std::min<size_t>(n - had, 1 << 24)), &did, &where) || did == 0)
        break;
#else
      const ssize_t did = ::pread(_fd, p + had, n - had, static_cast<off_t>(at + had));
      if (did <= 0) break;
#endif
      had += static_cast<size_t>(did);
    }
    return had;
  }

#ifdef _WIN32
  HANDLE _h = INVALID_HANDLE_VALUE;
#else
  int _fd = -1;
#endif
  bool _busy = false, _failed = false;
  uint64_t _size = 0;
  std::vector<uint8_t> _near;
  uint64_t _near_at = 0;
};

uint64_t big_endian(const uint8_t *p, int n) {
  uint64_t v = 0;
  for (int i = 0; i < n; i++) v = v << 8 | p[i];
  return v;
}

// ---- boxes in the file: from `at` up to `end`, one after another ----
struct Box {
  uint64_t at = 0, body = 0, end = 0;  // where it begins, where what is in it does, and where the next one does
  std::string kind;
};
bool box_at(File &f, uint64_t at, uint64_t end, Box &b) {
  uint8_t head[16];
  if (at + 8 > end || !f.read(at, head, 8)) return false;
  uint64_t size = big_endian(head, 4), header = 8;
  if (size == 1) {  // its size does not fit 32 bits
    if (at + 16 > end || !f.read(at + 8, head + 8, 8)) return false;
    size = big_endian(head + 8, 8), header = 16;
  } else if (size == 0) {  // up to the end of the file
    size = end - at;
  }
  if (size < header || size > end - at) return false;
  b = {at, at + header, at + size, std::string(reinterpret_cast<char *>(head + 4), 4)};
  return true;
}
bool find_box(File &f, uint64_t at, uint64_t end, std::string_view kind, Box &b) {
  while (box_at(f, at, end, b)) {
    if (b.kind == kind) return true;
    at = b.end;
  }
  return false;
}

// ---- boxes in memory ----
struct Bytes {
  const uint8_t *p = nullptr;
  size_t n = 0;
};
// fn(kind, what is in it, all of it) for each box in `in`. False: one does not fit.
template <class Fn>
bool each_box(Bytes in, Fn &&fn) {
  for (size_t at = 0; at < in.n;) {
    if (in.n - at < 8) return false;
    uint64_t size = big_endian(in.p + at, 4), header = 8;
    if (size == 1) {
      if (in.n - at < 16) return false;
      size = big_endian(in.p + at + 8, 8), header = 16;
    } else if (size == 0) {
      size = in.n - at;
    }
    if (size < header || size > in.n - at) return false;
    fn(std::string_view(reinterpret_cast<const char *>(in.p + at + 4), 4),
       Bytes{in.p + at + header, static_cast<size_t>(size - header)}, Bytes{in.p + at, static_cast<size_t>(size)});
    at += static_cast<size_t>(size);
  }
  return true;
}
Bytes child(Bytes in, std::string_view kind) {  // the first of its kind, or none
  Bytes found;
  each_box(in, [&](std::string_view k, Bytes body, Bytes) {
    if (k == kind && !found.p) found = body;
  });
  return found;
}
// A box's numbers, one after another. Past its end they are 0, and ok is false.
struct Numbers {
  Bytes b;
  size_t at = 0;
  bool ok = true;
  uint64_t next(int bytes) {
    if (b.n - at < size_t(bytes)) {
      ok = false, at = b.n;
      return 0;
    }
    at += size_t(bytes);
    return big_endian(b.p + at - bytes, bytes);
  }
};

// The length a movie header (mvhd) says, in seconds
double seconds_in(Bytes mvhd) {
  Numbers n{mvhd};
  const bool wide = n.next(1) == 1;  // then: flags; made, changed; ticks a second; the length in those
  n.next(wide ? 19 : 11);
  const uint64_t ticks = n.next(4), length = n.next(wide ? 8 : 4);
  return n.ok && ticks ? double(length) / double(ticks) : 0;
}

// ---- a clip in fragments: a header (moov) that only describes the track, then its pictures in parts of a third of a
// second, each a list of them (moof) ahead of their bytes (mdat) ----
struct Track {
  uint32_t id = 0;
  uint64_t movie_ticks = 0, ticks = 0;         // a second, in the movie's header and in the track's
  uint32_t lasts = 0, bytes = 0, flags = 0;    // a picture's, where a fragment does not say
};
bool track_in(Bytes moov, Track &t) {
  int tracks = 0;
  each_box(moov, [&](std::string_view kind, Bytes body, Bytes) {
    if (kind == "mvhd") {
      Numbers n{body};
      n.next(n.next(1) == 1 ? 19 : 11);
      t.movie_ticks = n.next(4);
    } else if (kind == "trak") {
      tracks++;
      Numbers head{child(body, "tkhd")}, media{child(child(body, "mdia"), "mdhd")};
      head.next(head.next(1) == 1 ? 19 : 11);
      t.id = static_cast<uint32_t>(head.next(4));
      media.next(media.next(1) == 1 ? 19 : 11);
      t.ticks = media.next(4);
      // (a header that lists pictures of its own ahead of the fragments' is not what the encoder here writes)
      Numbers sizes{child(child(child(child(body, "mdia"), "minf"), "stbl"), "stsz")};
      sizes.next(8);
      if (sizes.next(4) != 0) tracks++;
    }
  });
  bool found = false;
  each_box(child(moov, "mvex"), [&](std::string_view kind, Bytes body, Bytes) {
    Numbers n{body};
    if (kind != "trex" || n.next(4) != 0 || n.next(4) != t.id) return;
    n.next(4);  // which description: there is one
    t.lasts = static_cast<uint32_t>(n.next(4)), t.bytes = static_cast<uint32_t>(n.next(4));
    t.flags = static_cast<uint32_t>(n.next(4));
    found = n.ok;
  });
  return tracks == 1 && found && t.id && t.ticks && t.movie_ticks;
}

// The pictures as an ordinary MP4 lists them
struct Samples {
  struct Chunk {
    uint64_t at = 0;  // in the file
    uint32_t samples = 0;
  };
  std::vector<uint32_t> bytes, lasts;  // each one's size, and for how many ticks it stands
  std::vector<int32_t> later;          // ... and how long after its turn in the file it is shown (B-frames)
  std::vector<uint32_t> keys;          // which are key frames, counted from 1
  std::vector<Chunk> chunks;           // runs of them that lie one behind another
  uint64_t ticks = 0;                  // all of them
  uint64_t gap = 0;                    // (of one fragment: ticks its time is after the end of the one before)
};

constexpr uint32_t kNoKey = 0x01010000;  // in a picture's flags: it needs others, or is no place to begin at

// One fragment's pictures. False: its list is not whole, or their bytes are not all in the file. data_end: where the
// last of them ends.
bool fragment(Bytes moof, uint64_t moof_at, uint64_t file_end, const Track &t, uint64_t began, Samples &s,
              uint64_t &data_end) {
  bool ok = true;
  ok &= each_box(moof, [&](std::string_view kind, Bytes traf, Bytes) {
    if (kind != "traf") return;
    Numbers h{child(traf, "tfhd")};
    const uint32_t said = static_cast<uint32_t>(h.next(4)) & 0xffffff;
    if (h.next(4) != t.id) return;
    const uint64_t base = said & 0x1 ? h.next(8) : moof_at;
    if (said & 0x2) h.next(4);
    const uint32_t lasts = said & 0x8 ? static_cast<uint32_t>(h.next(4)) : t.lasts;
    const uint32_t bytes = said & 0x10 ? static_cast<uint32_t>(h.next(4)) : t.bytes;
    const uint32_t flags = said & 0x20 ? static_cast<uint32_t>(h.next(4)) : t.flags;
    ok &= h.ok;
    if (const Bytes b = child(traf, "tfdt"); b.p && s.bytes.empty()) {
      Numbers d{b};
      const bool wide = d.next(4) >> 24 == 1;
      const uint64_t time = d.next(wide ? 8 : 4);
      if (d.ok && time > began) s.gap = time - began;
    }
    uint64_t at = base;  // a run's bytes follow those of the run before, unless it says where they are
    ok &= each_box(traf, [&](std::string_view k, Bytes b, Bytes) {
      if (k != "trun") return;
      Numbers r{b};
      const uint32_t head = static_cast<uint32_t>(r.next(4)), has = head & 0xffffff;
      const uint32_t count = static_cast<uint32_t>(r.next(4));
      if (has & 0x1) at = base + static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(r.next(4))));
      const uint32_t first = has & 0x4 ? static_cast<uint32_t>(r.next(4)) : flags;
      const size_t each = 4 * size_t(std::popcount(has & 0xf00));
      if (!r.ok || (each ? count > (b.n - r.at) / each : count > 1u << 20)) {  // (more than the list can hold)
        ok = false;
        return;
      }
      if (count) s.chunks.push_back({at, count});
      for (uint32_t i = 0; i < count; i++) {
        const uint32_t d = has & 0x100 ? static_cast<uint32_t>(r.next(4)) : lasts;
        const uint32_t z = has & 0x200 ? static_cast<uint32_t>(r.next(4)) : bytes;
        const uint32_t f = has & 0x400 ? static_cast<uint32_t>(r.next(4)) : i == 0 ? first : flags;
        const int32_t c = has & 0x800 ? static_cast<int32_t>(r.next(4)) : 0;
        s.bytes.push_back(z), s.lasts.push_back(d), s.later.push_back(c);
        if (!(f & kNoKey)) s.keys.push_back(static_cast<uint32_t>(s.bytes.size()));
        at += z, s.ticks += d;
      }
      ok &= r.ok && at <= file_end;
      data_end = std::max(data_end, at);
    });
  });
  return ok && !s.bytes.empty();
}

// ---- the index: the header again, with every picture's place, size and time in it ----
template <class T, class Fn>
void runs_of(const std::vector<T> &v, Fn &&fn) {  // fn(how many, of what) for each run of the same
  for (size_t i = 0, j; i < v.size(); i = j) {
    for (j = i + 1; j < v.size() && v[j] == v[i]; j++) {
    }
    fn(j - i, v[i]);
  }
}
std::string table(std::string_view kind, int version, const std::string &rows, size_t count) {
  std::string body;
  put(body, uint64_t(version) << 24, 4), put(body, count, 4);
  return box(kind, body + rows);
}
std::string tables_of(const Samples &s) {
  std::string out, rows;
  size_t count = 0;
  runs_of(s.lasts, [&](size_t n, uint32_t ticks) { put(rows, n, 4), put(rows, ticks, 4), count++; });
  out += table("stts", 0, rows, count);
  if (std::any_of(s.later.begin(), s.later.end(), [](int32_t c) { return c != 0; })) {
    rows.clear(), count = 0;
    runs_of(s.later, [&](size_t n, int32_t ticks) { put(rows, n, 4), put(rows, uint32_t(ticks), 4), count++; });
    // (signed, where one is shown ahead of its turn)
    out += table("ctts", *std::min_element(s.later.begin(), s.later.end()) < 0, rows, count);
  }
  if (s.keys.size() != s.bytes.size()) {  // (without the list every picture is a key frame)
    rows.clear();
    for (const uint32_t k : s.keys) put(rows, k, 4);
    out += table("stss", 0, rows, s.keys.size());
  }
  rows.clear(), count = 0;
  for (size_t i = 0; i < s.chunks.size(); i++)
    if (i == 0 || s.chunks[i].samples != s.chunks[i - 1].samples)
      put(rows, i + 1, 4), put(rows, s.chunks[i].samples, 4), put(rows, 1, 4), count++;
  out += table("stsc", 0, rows, count);
  rows.clear();
  for (const uint32_t z : s.bytes) put(rows, z, 4);
  std::string sizes;
  put(sizes, 0, 8), put(sizes, s.bytes.size(), 4);  // version; no one size for all; how many
  out += box("stsz", sizes + rows);
  const bool wide = s.chunks.back().at > 0xffffffffu;  // places beyond 4 GB
  rows.clear();
  for (const auto &c : s.chunks) put(rows, c.at, wide ? 8 : 4);
  return out + table(wide ? "co64" : "stco", 0, rows, s.chunks.size());
}

// A length in a header box, `at` bytes into it where the box counts in 32 bits
void set_length(std::string &b, size_t header, size_t at, uint64_t v) {
  const bool wide = b.size() > header && b[header] == 1;
  const size_t where = header + at + (wide ? 8 : 0);
  if (b.size() < where + (wide ? 8 : 4)) return;
  std::string n;
  put(n, wide ? v : std::min<uint64_t>(v, 0xffffffffu), wide ? 8 : 4);
  b.replace(where, n.size(), n);
}

// What is in the fragments' header (or in a box of it), as the ordinary MP4 has it: without the word that fragments
// follow, with the lengths, and with the pictures' tables.
std::string whole_header(Bytes in, std::string_view of, const Samples &s, uint64_t movie_length) {
  std::string out;
  each_box(in, [&](std::string_view kind, Bytes body, Bytes all) {
    const auto is = [&](std::initializer_list<std::string_view> kinds) {
      return std::find(kinds.begin(), kinds.end(), kind) != kinds.end();
    };
    if (kind == "mvex" || (of == "stbl" && is({"stts", "ctts", "stss", "stsc", "stsz", "stz2", "stco", "co64"})))
      return;
    if (is({"trak", "mdia", "minf", "stbl", "edts"})) {
      out += box(kind, whole_header(body, kind, s, movie_length) + (kind == "stbl" ? tables_of(s) : ""));
      return;
    }
    std::string copy(reinterpret_cast<const char *>(all.p), all.n);
    const size_t header = all.n - body.n;
    if (kind == "mvhd") set_length(copy, header, 16, movie_length);
    if (kind == "tkhd") set_length(copy, header, 20, movie_length);
    if (kind == "mdhd") set_length(copy, header, 16, s.ticks);
    // (a list of one part of no length says "all there is" in fragments)
    if (kind == "elst" && body.n >= 12 && big_endian(body.p + 4, 4) == 1 &&
        big_endian(body.p + 8, body.p[0] == 1 ? 8 : 4) == 0)
      set_length(copy, header, 8, movie_length);
    out += copy;
  });
  return out;
}

bool read_box(File &f, const Box &b, uint64_t most, std::vector<uint8_t> &to) {
  if (b.end - b.body > most) return false;
  to.resize(static_cast<size_t>(b.end - b.body));
  return to.empty() || f.read(b.body, to.data(), to.size());
}

}  // namespace

double mp4_seconds(const fs::path &p) {
  File f(p, false);
  Box moov, mvhd;
  uint8_t b[32]{};
  if (!f.ok() || !find_box(f, 0, f.size(), "moov", moov) || !find_box(f, moov.body, moov.end, "mvhd", mvhd) ||
      mvhd.end - mvhd.body < 20)
    return 0;
  const size_t n = static_cast<size_t>(std::min<uint64_t>(sizeof b, mvhd.end - mvhd.body));
  return f.read(mvhd.body, b, n) ? seconds_in({b, n}) : 0;
}

double mp4_made_whole(const fs::path &p) {
  File f(p, true);
  if (f.busy()) return -1;
  if (!f.ok()) {  // (a file that may only be read)
    const double seconds = mp4_seconds(p);
    return seconds > 0 ? seconds : -1;
  }
  Box moov;
  std::vector<uint8_t> header, list;
  if (!find_box(f, 0, f.size(), "moov", moov) || !read_box(f, moov, 1 << 28, header)) return f.failed() ? -1 : 0;
  const Bytes in{header.data(), header.size()};
  Track t;
  if (!child(in, "mvex").p || !track_in(in, t)) return seconds_in(child(in, "mvhd"));  // ordinary, or not ours to mend

  // Every fragment that is whole. What follows the last of them (one cut short, the fragments' own index, an index
  // of ours that did not come to its end) is of no use.
  Samples s;
  uint64_t whole_until = moov.end;
  Box b;
  for (uint64_t at = moov.end; box_at(f, at, f.size(), b); at = b.end) {
    if (b.kind != "moof") continue;
    Samples part;
    uint64_t data_end = b.end;
    if (!read_box(f, b, 1 << 26, list) ||
        !fragment({list.data(), list.size()}, b.at, f.size(), t, s.ticks, part, data_end))
      break;
    if (!s.lasts.empty()) s.lasts.back() += static_cast<uint32_t>(part.gap), s.ticks += part.gap;
    for (const uint32_t k : part.keys) s.keys.push_back(k + static_cast<uint32_t>(s.bytes.size()));
    s.bytes.insert(s.bytes.end(), part.bytes.begin(), part.bytes.end());
    s.lasts.insert(s.lasts.end(), part.lasts.begin(), part.lasts.end());
    s.later.insert(s.later.end(), part.later.begin(), part.later.end());
    s.chunks.insert(s.chunks.end(), part.chunks.begin(), part.chunks.end());
    s.ticks += part.ticks;
    whole_until = data_end;
  }
  if (f.failed()) return -1;  // (there may be more behind that place: nothing is written over it)
  if (s.bytes.empty()) return 0;
  const double seconds = double(s.ticks) / double(t.ticks);

  // The index behind the last fragment, and on the disk; only then the one word that makes the file an ordinary MP4:
  // "mdat" where the fragments' header began, over all there is up to the index, so that the old header and the
  // fragments' lists are bytes among the pictures'. Ended before that word, the file is the fragments it was, with
  // something behind them that this finds again; after it, it is whole. The word is 16 bytes in the file's first
  // sector, which a disk writes all of or none.
  const std::string index = box("moov", whole_header(in, "moov", s, (s.ticks * t.movie_ticks + t.ticks / 2) / t.ticks));
  std::string word;
  put(word, 1, 4), word += "mdat", put(word, whole_until - moov.at, 8);
  if (f.write(whole_until, index.data(), index.size()) && f.end_at(whole_until + index.size()) && f.on_disk() &&
      f.write(moov.at, word.data(), word.size()))
    f.on_disk();
  return seconds;
}

}  // namespace kp::desk
