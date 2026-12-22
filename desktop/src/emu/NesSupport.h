// Regions, cartridge images and palettes of the NES (port of Emu/NESSupport.swift). No SDL / GUI.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace zx {

using Bytes = std::vector<uint8_t>;

// The region the user can pick in Machine > NES Region. Values are those of NESRegion (nesmachine.h).
enum class NesRegionChoice : int { Auto = 0, Ntsc = 1, Pal = 2, Dendy = 3 };
constexpr NesRegionChoice kNesRegionChoices[] = {NesRegionChoice::Auto, NesRegionChoice::Ntsc, NesRegionChoice::Pal,
                                                 NesRegionChoice::Dendy};
const char* nesRegionTitle(NesRegionChoice r);   // "Auto", "NTSC", ...
const char* nesRegionKey(NesRegionChoice r);     // "auto", "ntsc", ... (JSON)
NesRegionChoice nesRegionFromKey(const std::string& key);   // Auto if unknown

// A cartridge image ready to load: the .nes bytes (already taken out of a zip).
struct NesCartridge {
    Bytes data;
    std::string name;
    NesRegionChoice region = NesRegionChoice::Auto;
};

struct NesRomInfo { uint32_t crc32 = 0; NesRegionChoice region = NesRegionChoice::Ntsc; };
// The CRC32 and detected region, without loading anything; nothing (and a message) if the image is bad.
std::optional<NesRomInfo> nesRomInfo(const Bytes& data, const std::string& name, std::string* error = nullptr);
// The name a game is known by: the file name without its .nes extension.
std::string nesGameName(const std::string& file);

// The decoded palette of a region (raw NESRegion value): 512 x 3 sRGB floats in 0...1. Thread-safe.
const std::vector<float>& nesPalette(int region);
// PNG of a framebuffer (NES_SCREEN_W x NES_SCREEN_H) in the region's palette.
Bytes nesPng(const uint16_t* framebuffer, int region);

}  // namespace zx
