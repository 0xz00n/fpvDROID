// fpvDROID tools: what a recording's metadata says, for kp_replay and the simulated receiver (kp_sim's KP_SIM_FILE).
// NAME.cs16's NAME.json (wsdr_probe, kp_gen, the app) or NAME.sigmf-data's NAME.sigmf-meta.
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace kp {

// The number after "key": in a metadata file's text; NAN where the key is not there.
inline double json_number(const std::string &txt, const char *key) {
  const auto p = txt.find(std::string("\"") + key + "\"");
  if (p == std::string::npos) return NAN;
  const auto c = txt.find(':', p + std::strlen(key) + 2);  // after the key (sigmf keys contain ':')
  return std::atof(txt.c_str() + c + 1);
}

// What a recording's metadata says (NAN: not said).
struct RecordingMeta {
  std::string file;       // the metadata file it comes from (none found: the one looked for)
  bool found = false;     // there was one
  double fs = NAN;        // samples a second (the one given, where it says none)
  double centre = NAN;    // the stream's centre (Hz)
  double shift = NAN;     // one of the app's own: where it watched the carrier, off the centre (shift_hz)
  bool from_app = false;  // the app made it ("source":"fpvDROID watch"): it went through the chip
};

// The metadata of the recording in `recording`; fs where it gives no rate. Path B of one of the app's recordings,
// NAME_b.cs16, has no .json of its own (recording.h): NAME.json, path A's, is the stream's, rate and centre the same
// for both paths. Its path_b is not held against the file's name: that is the name the phone gave it, which a
// recording renamed since no longer has.
inline RecordingMeta read_recording_meta(const std::string &recording, double fs) {
  const auto dot = recording.rfind('.');
  const std::string base = recording.substr(0, dot), ext = dot == std::string::npos ? "" : recording.substr(dot);
  const bool sigmf = ext == ".sigmf-data";
  RecordingMeta meta;
  meta.file = base + (sigmf ? ".sigmf-meta" : ".json");
  meta.fs = fs;
  std::ifstream m(meta.file);
  if (!m && !sigmf && base.ends_with("_b")) {
    const std::string a = base.substr(0, base.size() - 2) + ".json";
    m.open(a);
    if (m) {
      std::fprintf(stderr, "path B: rate and centre from %s (path A's)\n", a.c_str());
      meta.file = a;
    }
  }
  if (!m) return meta;
  meta.found = true;
  const std::string txt((std::istreambuf_iterator<char>(m)), {});
  meta.from_app = txt.find(" watch\"") != std::string::npos;
  if (const double r = json_number(txt, sigmf ? "core:sample_rate" : "sample_rate"); !std::isnan(r)) meta.fs = r;
  if (sigmf) {
    meta.centre = json_number(txt, "core:frequency");
  } else if (const double c = json_number(txt, "centre_hz"); !std::isnan(c)) {  // kp_gen's and the app's
    meta.centre = c;
    meta.shift = json_number(txt, "shift_hz");  // the app's alone
  } else {  // wsdr_probe's: the primary channel, the centre 10 MHz above it at BW40
    const double ch = json_number(txt, "channel") + (meta.fs >= 40e6 ? 2 : 0);
    meta.centre = (5000 + 5 * ch) * 1e6;
  }
  return meta;
}

}  // namespace kp
