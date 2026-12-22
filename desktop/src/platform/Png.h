#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace zx {
// Minimal PNG writer (uncompressed deflate, RGBA 8-bit). For test snapshots.
bool writePngRgba(const std::string& path, int w, int h, const uint8_t* rgba);
// Decodes a PNG to RGBA, 8 bits, top row first.
bool decodePngRgba(const std::vector<uint8_t>& file, int& w, int& h, std::vector<uint8_t>& rgba);
}  // namespace zx
