// The boxes are ISO/IEC 14496-12's, and avc1, avcC, hvc1 and hvcC 14496-15's; an NAL unit's kinds are table 7-1 of
// H.264 and of H.265.
#include "clip_fragments.h"

#include <algorithm>
#include <ctime>

#include "mp4_box.h"

namespace kp::desk {
namespace {

// What a unit is to an MP4
enum class Unit { Picture, KeyPicture, Set, Useless, Other };
struct Kind {
  Unit unit;
  size_t set = 0;  // which of the sets, in the header's order
};
Kind kind_of(Codec codec, uint8_t first) {
  if (codec == Codec::H264) {
    const int k = first & 31;
    if (k == 7 || k == 8) return {Unit::Set, size_t(k - 7)};  // SPS, PPS
    return {k == 5 ? Unit::KeyPicture : k < 5 ? Unit::Picture : k == 9 || k == 12 ? Unit::Useless : Unit::Other};
  }
  const int k = first >> 1 & 63;
  if (k >= 32 && k <= 34) return {Unit::Set, size_t(k - 32)};  // VPS, SPS, PPS
  if (k == 35 || k == 38) return {Unit::Useless};
  return {k >= 16 && k <= 21 ? Unit::KeyPicture : k < 32 ? Unit::Picture : Unit::Other};
}

// fn(its bytes, how many) for each NAL unit
template <class Fn>
void each_nal(const uint8_t *p, size_t size, Fn &&fn) {
  const auto start = [&](size_t from) {  // of the next 0 0 1; size: there is none
    for (size_t i = from; i + 3 <= size; i++) {
      if (p[i + 2] > 1) i += 2;  // (no such place in these three)
      else if (!p[i] && !p[i + 1] && p[i + 2] == 1) return i;
    }
    return size;
  };
  for (size_t at = start(0); at < size;) {
    const size_t begins = at + 3, next = start(begins);
    size_t ends = next;
    while (ends > begins && !p[ends - 1]) ends--;  // (a unit never ends in a 0: those are the next one's)
    if (ends > begins + 2) fn(p + begins, ends - begins);
    at = next;
  }
}

std::string full_box(std::string_view kind, uint32_t version_and_flags, const std::string &body) {
  std::string s;
  put(s, version_and_flags, 4);
  return box(kind, s + body);
}

std::string counted(const std::string &set) {
  std::string s;
  put(s, set.size(), 2);
  return s + set;
}

// What is in avcC: the profile and level, as the SPS has them, and the two sets themselves
std::string h264_setup(const std::vector<std::string> &sets) {
  if (sets[0].size() < 4) return "";
  std::string s;
  put(s, 1, 1);
  s += sets[0].substr(1, 3);
  put(s, 0xff, 1), put(s, 0xe1, 1);  // a length ahead of a unit: 4 bytes; one SPS
  s += counted(sets[0]);
  put(s, 1, 1);
  s += counted(sets[1]);
  if (sets[0][1] == 100) put(s, 0xfdf8f800, 4);  // (High says it once more: 4:2:0, 8 bits)
  return s;
}

// What is in hvcC: the same of H.265's three
std::string h265_setup(const std::vector<std::string> &sets) {
  const std::string &sps = sets[1];
  std::string plain;  // without the 3 that keeps two 0s in it from looking like a start
  for (size_t i = 0; i < sps.size() && plain.size() < 15; i++)
    if (!(i >= 2 && sps[i] == 3 && !sps[i - 1] && !sps[i - 2])) plain += sps[i];
  if (plain.size() < 15) return "";
  const auto layers = static_cast<uint8_t>(plain[2]);  // (after the unit's own two bytes)
  std::string s;
  put(s, 1, 1);
  s += plain.substr(3, 12);  // profile, what it is compatible with, constraints, level
  put(s, 0xf000, 2);         // no least size of a picture's parts, and
  put(s, 0xfc, 1);           // ... nothing on how they could be decoded side by side
  put(s, 0xfc | 1, 1);       // 4:2:0
  put(s, 0xf8, 1), put(s, 0xf8, 1);  // 8 bits, both
  put(s, 0, 2);                      // the pictures a second: not said
  put(s, ((layers >> 1 & 7) + 1) << 3 | (layers & 1) << 2 | 3, 1);  // layers in time; a length ahead of a unit: 4 bytes
  put(s, sets.size(), 1);
  for (size_t i = 0; i < sets.size(); i++) {
    put(s, 0x80 | (32 + i), 1), put(s, 1, 2);  // all there are of the kind: one
    s += counted(sets[i]);
  }
  return s;
}

constexpr uint32_t kKey = 0x02000000, kNoKey = 0x01010000;  // a picture's flags: needs no other; needs others

}  // namespace

ClipFragments::ClipFragments(const ClipFormat &f, Codec codec, bool bt709, const std::filesystem::path &path)
    : _format(f), _codec(codec), _bt709(bt709), _trial(path.empty()) {
  if (!_trial) _file.open(path, std::ios::binary | std::ios::trunc);
}

bool ClipFragments::write(const std::string &s) {
  if (_trial) return true;
  // (each time as far as the system: what the app still holds is gone with it)
  return static_cast<bool>(_file.write(s.data(), static_cast<std::streamsize>(s.size())).flush());
}

// The header: an MP4's, but with no picture in its lists and with the word that fragments follow (mvex)
bool ClipFragments::begin(const std::vector<std::string> &sets) {
  const bool h265 = _codec == Codec::H265;
  const std::string setup = h265 ? h265_setup(sets) : h264_setup(sets);
  if (setup.empty()) return false;
  const auto ticks = static_cast<uint64_t>(_format.rate.num);
  const uint64_t now = static_cast<uint64_t>(std::time(nullptr)) + 2082844800;  // s since 1904
  const auto noughts = [](size_t n) { return std::string(n, '\0'); };
  std::string matrix;
  for (const uint32_t v : {0x10000u, 0u, 0u, 0u, 0x10000u, 0u, 0u, 0u, 0x40000000u}) put(matrix, v, 4);  // as it is

  std::string mvhd;
  put(mvhd, now, 4), put(mvhd, now, 4), put(mvhd, ticks, 4), put(mvhd, 0, 4);
  put(mvhd, 0x10000, 4), put(mvhd, 0x100, 2);  // at its own speed, and loudness
  mvhd += noughts(10) + matrix + noughts(24);
  put(mvhd, 2, 4);  // the next track's number
  std::string tkhd;
  put(tkhd, now, 4), put(tkhd, now, 4), put(tkhd, 1, 4);  // it is number 1
  tkhd += noughts(24) + matrix;
  put(tkhd, uint64_t(_format.width) << 16, 4), put(tkhd, uint64_t(_format.height) << 16, 4);
  std::string mdhd;
  put(mdhd, now, 4), put(mdhd, now, 4), put(mdhd, ticks, 4), put(mdhd, 0, 4);
  put(mdhd, 0x55c4, 2), put(mdhd, 0, 2);  // of no language ("und")

  std::string colour = "nclx";
  for (const int k : {_bt709 ? 1 : kColourPrimaries, _bt709 ? 1 : kColourTransfer, _bt709 ? 1 : kColourMatrix})
    put(colour, static_cast<uint64_t>(k), 2);
  put(colour, 0, 1);  // the limited range
  std::string square;
  put(square, 1, 4), put(square, 1, 4);
  std::string entry = noughts(6);
  put(entry, 1, 2);  // the pictures are in this file
  entry += noughts(16);
  put(entry, static_cast<uint64_t>(_format.width), 2), put(entry, static_cast<uint64_t>(_format.height), 2);
  put(entry, 0x480000, 4), put(entry, 0x480000, 4);  // 72 dots an inch, as all say
  entry += noughts(4);
  put(entry, 1, 2);  // a picture each
  entry += noughts(32);
  put(entry, 24, 2), put(entry, 0xffff, 2);  // colours, and no table of them
  entry += box(h265 ? "hvcC" : "avcC", setup) + box("colr", colour) + box("pasp", square);

  std::string one, trex;
  put(one, 1, 4);
  put(trex, 1, 4), put(trex, 1, 4);
  const std::string none = noughts(4);
  const std::string lists = full_box("stsd", 0, one + box(h265 ? "hvc1" : "avc1", entry)) + full_box("stts", 0, none) +
                            full_box("stsc", 0, none) + full_box("stsz", 0, none + none) + full_box("stco", 0, none);
  const std::string minf = full_box("vmhd", 1, noughts(8)) +
                           box("dinf", full_box("dref", 0, one + full_box("url ", 1, ""))) + box("stbl", lists);
  const std::string hdlr = noughts(4) + "vide" + noughts(12) + "fpvDROID" + noughts(1);
  const std::string trak = full_box("tkhd", 3, tkhd) +
                           box("mdia", full_box("mdhd", 0, mdhd) + full_box("hdlr", 0, hdlr) + box("minf", minf));
  return write(box("ftyp", "mp42" + none + "mp42isomiso5" + (h265 ? "hvc1" : "avc1")) +
               box("moov", full_box("mvhd", 0, mvhd) + box("trak", trak) +
                               box("mvex", full_box("trex", 0, trex + noughts(12)))));
}

// The pictures there are, the last of them standing until that place
bool ClipFragments::fragment(int64_t until) {
  std::string mfhd, tfhd, tfdt, trun;
  put(mfhd, ++_fragments, 4);
  put(tfhd, 1, 4);
  put(tfdt, static_cast<uint64_t>(_pictures[0].n * _format.rate.den), 8);
  put(trun, _pictures.size(), 4);
  const size_t place = trun.size();  // where it says how far on their bytes are: known once the list is made
  put(trun, 0, 4);
  for (size_t i = 0; i < _pictures.size(); i++) {
    const int64_t next = i + 1 < _pictures.size() ? _pictures[i + 1].n : until;
    put(trun, static_cast<uint64_t>((next - _pictures[i].n) * _format.rate.den), 4);
    put(trun, _pictures[i].bytes, 4);
    put(trun, _pictures[i].key ? kKey : kNoKey, 4);
  }
  const auto list = [&] {
    return box("moof", full_box("mfhd", 0, mfhd) +
                           box("traf", full_box("tfhd", 0x020000, tfhd) +  // (places are counted from the moof)
                                           full_box("tfdt", 0x01000000, tfdt) +
                                           full_box("trun", 0x000701, trun)));  // where; and each one's three figures
  };
  std::string far;
  put(far, list().size() + 8, 4);
  trun.replace(place, far.size(), far);
  const bool ok = write(list() + box("mdat", _bytes));
  _pictures.clear(), _bytes.clear();
  return ok;
}

bool ClipFragments::add(const uint8_t *bytes, size_t size, int64_t n) {
  if (_failed) return false;
  std::vector<std::string> sets(_codec == Codec::H265 ? 3 : 2);
  std::string picture;
  bool key = false, any = false;
  each_nal(bytes, size, [&](const uint8_t *p, size_t length) {
    const Kind kind = kind_of(_codec, p[0]);
    if (kind.unit == Unit::Useless) return;
    std::string unit(reinterpret_cast<const char *>(p), length);
    if (kind.unit == Unit::Set) {
      if (sets[kind.set].empty()) sets[kind.set] = unit;
      if (_sets.empty() || unit == _sets[kind.set]) return;  // they are in the header
    }
    key |= kind.unit == Unit::KeyPicture;
    any |= key || kind.unit == Unit::Picture;
    put(picture, length, 4);
    picture += unit;
  });
  _failed = true;  // until it is seen that all is well
  if (!any || (!_pictures.empty() && n <= _pictures.back().n)) return false;
  if (_sets.empty()) {
    if (!key || std::any_of(sets.begin(), sets.end(), [](const std::string &s) { return s.empty(); })) return false;
    if (!begin(sets)) return false;
    _sets = std::move(sets);
  }
  if (double(_pictures.size()) >= _format.rate.hz() / 3 && !fragment(n)) return false;
  _pictures.push_back({n, static_cast<uint32_t>(picture.size()), key});
  _bytes += picture;
  _failed = false;
  return true;
}

bool ClipFragments::end() {
  const bool ok = !_failed && !_sets.empty();
  const bool last = _pictures.empty() || fragment(_pictures.back().n + 1);
  _failed = true;  // it takes no more
  _file.close();
  return ok && last && (_trial || !_file.fail());
}

}  // namespace kp::desk
