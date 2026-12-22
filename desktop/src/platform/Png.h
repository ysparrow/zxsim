#pragma once
#include <cstdint>
#include <string>

namespace zx {
// Minimal PNG writer (uncompressed deflate, RGBA 8-bit). For test snapshots; Phase 3 can use stb for thumbnails.
bool writePngRgba(const std::string& path, int w, int h, const uint8_t* rgba);
}  // namespace zx
