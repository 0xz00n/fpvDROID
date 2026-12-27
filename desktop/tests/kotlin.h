// The Android app's own files, for the tests that hold the desktop's rules against them. (ctest runs them in desktop/.)
#pragma once
#include <fstream>
#include <iterator>
#include <string>

// name: "Settings.kt".
inline std::string kotlin_file(const std::string &name) {
  std::ifstream in("../android/app/src/main/java/com/fpvdroid/app/" + name, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

// The words of `const val NAME = ...` in s.
inline std::string kotlin_const(const std::string &s, const std::string &name) {
  const std::string is = "val " + name + " = ";
  const size_t at = s.find(is);
  if (at == std::string::npos) return "(no " + name + ")";
  std::string v = s.substr(at + is.size(), s.find_first_of("\r\n/", at) - at - is.size());
  std::erase_if(v, [](char c) { return c == ' ' || c == '_' || c == 'f'; });
  return v;
}
