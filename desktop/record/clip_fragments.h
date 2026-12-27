// fpvDROID desktop: an MP4 in fragments, of H.265 or H.264 pictures, written here as the encoder hands them over:
// Windows' own writer of fragments takes H.264 alone, and an ordinary MP4 is nothing until its last write. A header that
// only describes the track, then the pictures, a third of a second at a time: what is in the file is a clip at any
// moment, and mp4_made_whole() (clip_file.h) makes the ordinary MP4 of it.
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "encoder.h"

namespace kp::desk {

class ClipFragments {
public:
  // An empty path: a trial, whose pictures go nowhere. bt709: the pictures' colours are that, else kColour*.
  ClipFragments(const ClipFormat &f, Codec codec, bool bt709, const std::filesystem::path &path);
  // The next picture, as encoders have it: its parts (NAL units) each behind the bytes 0 0 1, the first picture's with
  // what a player needs to know ahead of all of them (SPS and PPS, and in H.265 VPS). n: its place on the clip's grid,
  // later than the last one's; that one stands until then. False: it is none of that, or it could not be written; no
  // more is taken.
  bool add(const uint8_t *bytes, size_t size, int64_t n);
  // The pictures that are still here into the file, which is closed. False: something could not be written, or there
  // was no picture at all.
  bool end();

private:
  struct Picture {
    int64_t n;
    uint32_t bytes;
    bool key;
  };
  bool begin(const std::vector<std::string> &sets);
  bool fragment(int64_t until);
  bool write(const std::string &s);

  const ClipFormat _format;
  const Codec _codec;
  const bool _bt709, _trial;
  std::ofstream _file;
  std::vector<std::string> _sets;  // the first picture's: they are in the file's header
  std::vector<Picture> _pictures;  // of the fragment under way
  std::string _bytes;              // ... and what is in them
  uint32_t _fragments = 0;
  bool _failed = false;
};

}  // namespace kp::desk
