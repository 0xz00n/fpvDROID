#include "recording.h"

#include <algorithm>

#include "log.h"

namespace kp {

namespace {
// Samples as int16 pairs, LA value << 4, as wsdr_probe writes .cs16.
void write_cs16(FILE *f, const std::vector<cf> &iq, size_t ns, std::vector<int16_t> &buf) {
  buf.resize(2 * ns);
  for (size_t i = 0; i < ns; i++) {
    buf[2 * i] = static_cast<int16_t>(static_cast<int>(iq[i].real()) * 16);
    buf[2 * i + 1] = static_cast<int16_t>(static_cast<int>(iq[i].imag()) * 16);
  }
  std::fwrite(buf.data(), 4, ns, f);
}
}  // namespace

void Recording::request(double seconds, const std::string &prefix) {
  std::lock_guard<std::mutex> l(_m);
  _req_s = seconds;
  _req_prefix = prefix;
}

void Recording::bank(const Stream &s, const std::vector<cf> &a, const PathB &path_b) {
  if (!_a && !begin(s)) return;
  const size_t ns = std::min<uint64_t>(a.size(), _left);
  std::vector<int16_t> buf;
  write_cs16(_a, a, ns, buf);
  if (_b) write_cs16(_b, path_b(), ns, buf);
  _left -= ns;
  _samples += ns;
  if (_left == 0) end(s.gain_db);
}

bool Recording::wanted() {
  if (_a) return true;
  std::lock_guard<std::mutex> l(_m);
  return _req_s > 0;
}

void Recording::close() {
  if (_a) std::fclose(_a), _a = nullptr;
  if (_b) std::fclose(_b), _b = nullptr;
}

// Takes up a request made with request(). False: there is none, or its file cannot be written.
bool Recording::begin(const Stream &s) {
  double secs;
  std::string prefix;
  {
    std::lock_guard<std::mutex> l(_m);
    secs = _req_s;
    prefix = _req_prefix;
    _req_s = 0;
  }
  if (secs <= 0) return false;
  _a = std::fopen((prefix + ".cs16").c_str(), "wb");
  if (!_a) {
    KP_LOGE("record: cannot open %s.cs16", prefix.c_str());
    return false;
  }
  std::setvbuf(_a, nullptr, _IOFBF, 1 << 20);
  _b = std::fopen((prefix + "_b.cs16").c_str(), "wb");
  if (_b) std::setvbuf(_b, nullptr, _IOFBF, 1 << 20);
  _prefix = prefix;
  _left = static_cast<uint64_t>(secs * s.fs);
  _samples = 0;
  _first = s;
  KP_LOGI("record: %.1f s at %.0f MS/s -> %s.cs16", secs, s.fs / 1e6, prefix.c_str());
  return true;
}

// Closes the files and writes PREFIX.json beside them.
void Recording::end(double gain_db) {
  std::fclose(_a);
  _a = nullptr;
  const bool with_b = _b != nullptr;
  if (_b) std::fclose(_b), _b = nullptr;
  const std::string base = _prefix.substr(_prefix.find_last_of("/\\") + 1);
  if (FILE *j = std::fopen((_prefix + ".json").c_str(), "w")) {
    std::fprintf(j, "{\"format\":\"cs16\",\"sample_rate\":%.0f,\"centre_hz\":%.0f,\"shift_hz\":%.0f,\"samples\":%llu,"
                 "\"source\":\"fpvDROID watch\",\"gain_db\":%.0f", _first.fs, _first.centre_hz, _first.shift_hz,
                 (unsigned long long)_samples, gain_db);
    if (with_b) std::fprintf(j, ",\"path_b\":\"%s_b.cs16\"", base.c_str());  // beside it, as Play RX writes it
    std::fprintf(j, "}\n");
    std::fclose(j);
  }
  KP_LOGI("record: done, %llu samples -> %s.cs16", (unsigned long long)_samples, _prefix.c_str());
}

}  // namespace kp
