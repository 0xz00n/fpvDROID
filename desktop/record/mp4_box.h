// fpvDROID desktop: what an MP4 is made of: numbers, the highest byte first, and boxes: a length, a kind, and what is
// in it.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace kp::desk {

inline void put(std::string &s, uint64_t v, int bytes) {
  for (int i = bytes - 1; i >= 0; i--) s += static_cast<char>(v >> (8 * i));
}
inline std::string box(std::string_view kind, const std::string &body) {
  std::string s;
  put(s, body.size() + 8, 4);
  return s.append(kind).append(body);
}

}  // namespace kp::desk
