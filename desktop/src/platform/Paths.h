// Application data dir, ROM search, small file helpers (all paths are UTF-8).
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace zx::paths {

using Bytes = std::vector<uint8_t>;

// Per-user data dir, trailing separator (SDL_GetPrefPath("", "ZXSim")); created. ZXSIM_PREF_DIR replaces it
// (an existing folder), so that test runs leave the user's settings alone.
std::string prefDir();
std::string exeDir();    // directory of the executable, trailing separator

bool readFile(const std::string& path, Bytes& out);
bool writeFile(const std::string& path, const void* data, size_t len);
bool fileExists(const std::string& path);

std::string fileName(const std::string& path);        // "dir/a.tap" -> "a.tap"
std::string extensionLower(const std::string& path);  // "dir/a.TAP" -> "tap"

// ROM search: ZXSIM_ROM (48.rom only) -> pref dir -> exe dir -> roms/ searched upwards from exe dir and cwd.
// Returns exactly 16384 bytes or nothing.
std::optional<Bytes> findRom(const std::string& name);
// Validates and copies a ROM into the pref dir. Returns an error message or empty on success.
std::string storeRom(const std::string& name, const Bytes& data);

// Directory holding raw.glsl etc: <exe>/shaders, else desktop/shaders searched upwards. Empty if none.
std::string findShaderDir();
// Directory holding skins.json and the images, trailing separator: <exe>/skins, the installed one, else
// Sources/ZXSim/Resources/Skins searched upwards. Empty if none.
std::string findSkinDir();

}  // namespace zx::paths
