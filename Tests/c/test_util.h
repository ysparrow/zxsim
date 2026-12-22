// Shared helpers for the ZXSim core tests.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <string>
#include <vector>
#include <fstream>
#include <iterator>
#include <doctest/doctest.h>

namespace zxt {

inline std::string source_dir() { return ZX_SOURCE_DIR; }

inline bool env_set(const char* name) {
  const char* v = std::getenv(name);
  return v != nullptr;   // like ProcessInfo.environment[...] != nil
}

inline bool read_file(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

inline bool read_text(const std::string& path, std::string& out) {
  std::vector<uint8_t> b;
  if (!read_file(path, b)) return false;
  out.assign(b.begin(), b.end());
  return true;
}

inline bool file_exists(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return (bool)f;
}

inline std::string fmt(const char* f, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, f);
  std::vsnprintf(buf, sizeof buf, f, ap);
  va_end(ap);
  return buf;
}

}  // namespace zxt
